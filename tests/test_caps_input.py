import copy,json,tempfile,time,unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import Mock, patch
from backend.desktop import Desktop
from backend.settings import Settings,DEFAULTS

class CapsInputTests(unittest.TestCase):
 def test_direct_group_skips_only_an_already_hidden_idle_menu(self):
  desktop=Desktop('',Mock(),runtime=Path('.'))
  desktop.gui=Mock()
  desktop.hwnd,desktop.target=7,42
  desktop.gui.IsWindowVisible.return_value=False
  desktop.gui.GetForegroundWindow.return_value=42
  desktop.hide=Mock()
  self.assertTrue(desktop.group_menu_idle())
  with patch.object(desktop,'window_lock') as lock:
   lock.acquire.return_value=False
   self.assertFalse(desktop.group_menu_idle())
   lock.acquire.assert_called_once_with(blocking=False)
   lock.release.assert_not_called()
  desktop.hide_for_group_shortcut()
  desktop.hide.assert_not_called()
  for key in ('visible','opening_menu','hold_active','restore_pending','menu_context_pending',
              'mask_preview','layer_tab_stage','color_editor_active','canvas_shape_epoch'):
   original=getattr(desktop,key,None)
   setattr(desktop,key,True)
   self.assertFalse(desktop.group_menu_idle())
   desktop.hide_for_group_shortcut()
   desktop.hide.assert_called_once()
   desktop.hide.reset_mock()
   setattr(desktop,key,original)
  desktop.gui.IsWindowVisible.return_value=True
  desktop.hide_for_group_shortcut()
  desktop.hide.assert_called_once()

 def test_early_escape_only_closes_the_opening_that_owns_it(self):
  desktop=Desktop('',Mock(),runtime=Path('.'))
  desktop.gui=Mock()
  desktop._native_config=Mock()
  desktop._is_menu_window=Mock(return_value=False)
  desktop.preview_pending_feedback=Mock()
  desktop.mask_preview=Mock()
  def show(**options):
   desktop.menu_epoch+=1
   desktop.visible=True
  desktop.open=show
  request=2**45+12
  desktop.hold_begin(menu_request=request)
  self.assertEqual(desktop.menu_ack,request)
  desktop.hide(menu_request=request-1)
  self.assertTrue(desktop.visible)
  desktop.mask_preview.cancel.assert_not_called()
  desktop.hide(menu_request=request)
  self.assertFalse(desktop.visible)
  desktop.mask_preview.cancel.assert_called_once()
  desktop.hide(menu_request=request)
  desktop.hold_begin(menu_request=request+1)
  desktop.hide(menu_request=request)
  desktop.menu_epoch+=1
  desktop.hide(menu_request=request+1)
  desktop.mask_preview.cancel.assert_called_once()
  self.assertTrue(desktop.visible)
  desktop.hide()
  self.assertFalse(desktop.visible)
 def test_cancel_before_show_or_pin_does_not_activate_menu(self):
  desktop=Desktop('',Mock(),runtime=Path('.'))
  desktop.gui=Mock()
  desktop._native_config=Mock()
  desktop.open=Mock()
  desktop.cancelled_opening=76
  desktop.hold_begin(menu_request=76)
  desktop.open.assert_not_called()
  self.assertEqual(desktop.menu_ack,76)
  desktop._scope=Mock(return_value=True)
  desktop._is_menu_window=Mock(return_value=False)
  desktop.preview_pending_feedback=Mock()
  desktop.opening_menu=(76,desktop.menu_epoch)
  desktop.visible=desktop.hold_active=True
  desktop.hold_pin()
  desktop.gui.SetForegroundWindow.assert_not_called()
  self.assertFalse(desktop.visible)
 def test_activation_during_hide_only_restores_our_menu(self):
  for after in (2,3):
   desktop=Desktop('',Mock(),runtime=Path('.'))
   desktop.target,desktop.hwnd=1,2
   desktop.visible=True
   desktop.gui=Mock()
   desktop.gui.GetForegroundWindow.side_effect=[1,after,after]
   desktop._is_menu_window=Mock(return_value=False)
   desktop._is_photoshop=Mock(return_value=True)
   desktop._native_config=Mock()
   desktop.preview_pending_feedback=Mock()
   desktop.hide()
   if after==2:desktop.gui.PostMessage.assert_called_once_with(2,0x8019,1,0)
   else:desktop.gui.PostMessage.assert_not_called()
 def test_rejected_open_retires_early_escape(self):
  desktop=Desktop('',Mock(),runtime=Path('.'))
  desktop._native_config=Mock()
  desktop.open=Mock(side_effect=RuntimeError('owner gone'))
  with self.assertRaisesRegex(RuntimeError,'owner gone'):
   desktop.hold_begin(menu_request=37)
  desktop._native_config.assert_called_once()
  self.assertEqual(desktop.menu_ack,37)
  self.assertIsNone(desktop.opening_menu)
  self.assertFalse(desktop.visible)
 def test_f5_migrates_to_conversion_and_later_custom_settings_survive(self):
  with tempfile.TemporaryDirectory() as folder:
   path=Path(folder)/'settings.json';old=copy.deepcopy(DEFAULTS)
   del old['shortcuts']['convertSmartObject'];old['shortcuts']['color']='f5'
   path.write_text(json.dumps(old),'utf-8');settings=Settings(path);value=settings.get()
   self.assertEqual(value['shortcuts']['convertSmartObject'],'f5');self.assertEqual(value['shortcuts']['color'],'')
   value['shortcuts']['convertSmartObject']='f6';settings.save(value)
   self.assertEqual(Settings(path).get()['shortcuts']['convertSmartObject'],'f6')
 def test_stock_collisions_migrate_and_custom_chords_survive(self):
  old=copy.deepcopy(DEFAULTS);old['shortcuts']={k:old['shortcuts'][k] for k in ('toggle','hide','select','color','moveToTop','moveToBottom')};old['shortcuts'].update(color='capslock+c',moveToTop='capslock+w',moveToBottom='f8')
  with tempfile.TemporaryDirectory() as folder:
   path=Path(folder)/'settings.json';path.write_text(json.dumps(old),'utf-8');value=Settings(path).get()['shortcuts']
  self.assertEqual(value['copyStyle'],'capslock+c');self.assertEqual(value['color'],'');self.assertEqual(value['selectAbove'],'capslock+w');self.assertEqual(value['moveToTop'],'');self.assertEqual(value['moveToBottom'],'f8')
 def test_step_shortcuts_removed_from_legacy_load_and_save(self):
  with tempfile.TemporaryDirectory() as folder:
   path=Path(folder)/'settings.json';old=copy.deepcopy(DEFAULTS)
   old['shortcuts'].update(moveUp='ctrl+capslock+w',moveDown='ctrl+capslock+s')
   path.write_text(json.dumps(old),'utf-8');settings=Settings(path)
   self.assertEqual(settings.get()['shortcuts']['moveUp'],'')
   self.assertEqual(settings.get()['shortcuts']['moveDown'],'')
   saved=settings.save(old)
   self.assertEqual(saved['shortcuts']['moveUp'],'');self.assertEqual(saved['shortcuts']['moveDown'],'')
   self.assertEqual(saved['shortcuts']['selectAbove'],'capslock+w')
   self.assertEqual(saved['shortcuts']['selectBelow'],'capslock+s')
 def test_shift_selection_bindings_migrate_without_restoring_move_shortcuts(self):
  with tempfile.TemporaryDirectory() as folder:
   path=Path(folder)/'settings.json';old=copy.deepcopy(DEFAULTS)
   del old['shortcuts']['extendAbove'];del old['shortcuts']['extendBelow']
   path.write_text(json.dumps(old),'utf-8');value=Settings(path).get()['shortcuts']
   self.assertEqual(value['extendAbove'],'shift+capslock+w');self.assertEqual(value['extendBelow'],'shift+capslock+s')
   self.assertEqual(value['moveUp'],'');self.assertEqual(value['moveDown'],'')
 def test_multi_selection_menu_allows_single_and_shift_navigation_but_not_style_single_commands(self):
  from backend.layer_context import require_menu_target
  from backend.tasks import TaskCancelled
  context={'session':'s','document_id':1,'layer_ids':[2,3],'kind':'mixed'}
  for name in ('selectAbove','selectBelow','extendAbove','extendBelow'):
   require_menu_target(context,name,dict(context))
  for name in ('copyStyle','editStyle'):
   with self.assertRaises(TaskCancelled):require_menu_target(context,name,dict(context))
  with self.assertRaises(TaskCancelled):require_menu_target(context,'extendAbove',{**context,'layer_ids':[3]})
 def ready(self,folder):
  d=Desktop('http://localhost',Mock());d.visible=True;d.hwnd=1;d.menu_epoch=7
  d.menu_context_pending={'id':'test','session':'s','folder':Path(folder),'epoch':7,'deadline':time.monotonic()+3}
  d.panel_context=SimpleNamespace(current={'kind':'layers','input_focused':False});d._scope=Mock(return_value=True);d._menu_message=Mock(return_value=1);d._native_config=Mock()
  return d
 def result(self,folder,**changes):
  v={'schema':1,'session':'s','menu_request_id':'test','document_id':2,'layer_ids':[3],'mask':15,'quick_mask':127,'kind':'pixel','plugin_time_ms':time.time()*1000,**changes}
  path=Path(folder)/'menu-context-result.json';path.write_text(json.dumps(v),'utf-8')
  # Back-to-back fixture writes can share Windows' timestamp tick; each
  # simulated publication here must have its own file version.
  import os
  self._fixture_stamp=max(time.time_ns(),getattr(self,'_fixture_stamp',0)+1_000_000)
  os.utime(path,ns=(self._fixture_stamp,self._fixture_stamp))
 def test_only_the_current_menu_request_can_enable_controls(self):
  with tempfile.TemporaryDirectory() as folder:
   d=self.ready(folder);self.result(folder,menu_request_id='previous');d._finish_menu_context();d._menu_message.assert_not_called()
   self.result(folder);d._finish_menu_context();self.assertEqual(d.menu_layer_context['layer_ids'],[3]);self.assertFalse(d.color_editor_active);self.assertIsNone(d.menu_context_pending)
 def test_first_verified_selection_wakes_status_only_for_host_without_document(self):
  with tempfile.TemporaryDirectory() as folder:
   d=self.ready(folder);d.status_changed=Mock()
   d.process=SimpleNamespace(poll=lambda:None,stdin=Mock())
   def status(name):
    d.event({'type':'status','data':{'photoshop':{'connected':True,'document':name}}})
   status(None)
   self.result(folder,menu_request_id='stale');d._finish_menu_context()
   d.status_changed.assert_not_called()
   self.result(folder,menu_phase='basic');d._finish_menu_context()
   d.status_changed.assert_called_once_with()
   self.result(folder);d._finish_menu_context()
   d.status_changed.assert_called_once_with()
   self.assertIsNone(d.menu_document_host)
   for case in ('warm','new-host','closed-doc','rejected'):
    d.status_changed.reset_mock()
    status('ready.psd')
    if case=='new-host':d.process=SimpleNamespace(poll=lambda:None,stdin=Mock())
    if case in ('closed-doc','rejected'):status(None)
    if case=='rejected':d._menu_message.return_value=0
    d.menu_context_pending=dict(self.ready(folder).menu_context_pending)
    self.result(folder);d._finish_menu_context()
    self.assertEqual(d.status_changed.call_count,int(case in ('new-host','closed-doc')),case)
 def test_menu_result_replaced_during_read_cannot_enable_previous_selection(self):
  with tempfile.TemporaryDirectory() as folder:
   d=self.ready(folder);self.result(folder)
   read=Path.read_text
   def replaced(path,*args,**kw):
    old=read(path,*args,**kw)
    self.result(folder,layer_ids=[4])
    return old
   with patch.object(Path,'read_text',replaced):
    d._finish_menu_context()
   d._menu_message.assert_not_called();self.assertIsNotNone(d.menu_context_pending)
   d._finish_menu_context()
   self.assertEqual(d.menu_layer_context['layer_ids'],[4])
 def test_menu_result_observed_after_ack_threshold_still_respects_absolute_deadline(self):
  with tempfile.TemporaryDirectory() as folder:
   for phase in ('reading','basic','completed'):
    with self.subTest(phase=phase):
     d=self.ready(folder);d._send_menu_event=Mock()
     d.menu_context_pending.update(ack_deadline=102.5,deadline=110,completion_deadline=130)
     self.result(folder,menu_phase=phase)
     with patch('backend.desktop.time.monotonic',return_value=103):d._finish_menu_context()
     if phase=='reading':
      self.assertTrue(d.menu_context_pending.get('acked'));d._menu_message.assert_not_called()
     else:
      self.assertEqual(d.menu_context_delivery['phase'],'applied')
     d._send_menu_event.assert_not_called()
   d=self.ready(folder);d._send_menu_event=Mock()
   d.menu_context_pending.update(ack_deadline=102.5,deadline=110,completion_deadline=130)
   self.result(folder,menu_phase='completed')
   with patch('backend.desktop.time.monotonic',return_value=111):d._finish_menu_context()
   self.assertEqual(d.menu_context_delivery['phase'],'retrying');d._menu_message.assert_not_called()
 def test_menu_budget_does_not_validate_foreign_or_recopy_applied_basic(self):
  with tempfile.TemporaryDirectory() as folder:
   d=self.ready(folder)
   with patch('backend.layer_context.validate',side_effect=AssertionError('foreign result')):
    for other in ({'menu_request_id':'old'},{'session':'old'}):
     self.result(folder,**other);d._finish_menu_context()
   self.result(folder,menu_phase='basic');d._finish_menu_context()
   with patch('backend.desktop.copy.deepcopy',side_effect=AssertionError('already applied')):
    d._finish_menu_context()
   self.assertEqual(d._menu_message.call_count,1)
 def test_bad_or_unrelated_menu_result_cannot_satisfy_late_ack(self):
  with tempfile.TemporaryDirectory() as folder:
   for invalid in ([],None,{'session':'old'},{'menu_request_id':'old'},{'schema':True},
                   {'plugin_time_ms':0},{'menu_phase':'bad'},{'layer_ids':[0]}):
    with self.subTest(invalid=invalid):
     d=self.ready(folder);d._send_menu_event=Mock()
     d.menu_context_pending.update(ack_deadline=time.monotonic()-.1,hook_tick_ms=1000)
     if isinstance(invalid,dict):self.result(folder,**invalid)
     else:(Path(folder)/'menu-context-result.json').write_text(json.dumps(invalid),'utf-8')
     d._finish_menu_context()
     self.assertEqual(d.menu_context_delivery['reason'],'ack-timeout')
     self.assertEqual(d.menu_context_pending['hook_tick_ms'],1000)
     self.assertEqual(d.menu_context_pending['attempt'],1);d._menu_message.assert_not_called()
 def test_completed_invalid_menu_result_never_waits_for_acked_completion_or_reenables_the_old_target(self):
  with tempfile.TemporaryDirectory() as folder:
   for invalid in ({'plugin_time_ms':time.time()*1000+30000},{'plugin_time_ms':0},{'layer_ids':[0]}):
    with self.subTest(invalid=invalid):
     d=self.ready(folder);d._send_menu_event=Mock();d.menu_context_canceller=Mock()
     old=d.menu_context_active=d.menu_context_pending
     old.update(ack_deadline=time.monotonic()+2,hook_tick_ms=1000,completion_deadline=time.monotonic()+30)
     self.result(folder,menu_phase='reading');d._finish_menu_context()
     self.assertTrue(old['acked'])
     self.result(folder,menu_phase='completed',**invalid);d._finish_menu_context()
     self.assertEqual(d.menu_context_delivery.get('reason'),'invalid-result')
     d._menu_message.assert_not_called()
     d._cancel_closed_menu_context();d.menu_context_canceller.assert_called_once_with(old)
     d.menu_context_requester=Mock(return_value={**old,'id':'next','acked':False})
     d.menu_context_pending['not_before']=0
     d._publish_menu_context();d._finish_menu_context()
     self.assertEqual(d.menu_context_pending['attempt'],1)
     d._menu_message.assert_not_called()
     self.result(folder,menu_request_id='next',layer_ids=[8]);d._finish_menu_context()
     self.assertEqual(d.menu_layer_context['layer_ids'],[8])
     self.assertEqual(d.menu_context_delivery['phase'],'applied')
 def test_invalid_final_menu_result_retries_only_once_on_ordinary_pending_read(self):
  with tempfile.TemporaryDirectory() as folder:
   for state in ('exhausted','partial','accepted','input','panel','foreground','clipboard','hover_return','busy_wake','text_target','stopped'):
    with self.subTest(state=state):
     d=self.ready(folder);d._send_menu_event=Mock()
     r=d.menu_context_pending
     r.update(ack_deadline=time.monotonic()+2,hook_tick_ms=1000,acked=True)
     if state=='exhausted':r['attempt']=1
     if state=='accepted':r['applied_phase']='basic'
     if state=='input':d.panel_context.current['input_focused']=True
     if state=='panel':d.panel_context.current['kind']='canvas'
     if state=='foreground':d._scope.return_value=False
     if state=='clipboard':d.clipboard_epoch=7
     if state=='stopped':d.stop.set()
     if state in ('hover_return','busy_wake','text_target'):r[state]=True
     self.result(folder,menu_phase='basic' if state=='partial' else 'completed',plugin_time_ms=0)
     d._finish_menu_context();d._finish_menu_context()
     d._menu_message.assert_not_called()
     if state=='exhausted':
      self.assertIsNone(d.menu_context_pending);self.assertEqual(d.menu_context_delivery['phase'],'error')
      d._send_menu_event.assert_called_once()
     else:
      self.assertIs(d.menu_context_pending,r);d._send_menu_event.assert_not_called()
 def test_closed_menu_only_reports_its_last_observed_read_stage_once(self):
  with tempfile.TemporaryDirectory() as folder:
   for stage in ('published','reading','foreground','rejected','accepted'):
    with self.subTest(stage=stage):
     d=self.ready(folder);d.hook_event_log=Mock();d.menu_context_canceller=Mock()
     d._windows_tick=Mock(return_value=150)
     r=d.menu_context_active=d.menu_context_pending
     r.update(hook_tick_ms=100,published_clock=time.perf_counter())
     if stage!='published':
      self.result(folder,menu_phase='reading');d._finish_menu_context()
     if stage in ('foreground','rejected','accepted'):
      d._scope.return_value=stage!='foreground'
      d._menu_message.return_value=int(stage=='accepted')
      self.result(folder,menu_phase='completed');d._finish_menu_context()
     d.visible=False
     d._cancel_closed_menu_context();d._cancel_closed_menu_context()
     d.menu_context_canceller.assert_called_once_with(r)
     d.hook_event_log.append.assert_called_once()
     call=d.hook_event_log.append.call_args
     if stage=='accepted':
      self.assertEqual(call.args,('menu.data_ready',))
     else:
      self.assertEqual(call.args,('menu.closed_pending',))
      self.assertEqual(call.kwargs,dict(epoch=7,hook_tick_ms=100,read_stage=stage))
 def test_no_closed_pending_event_for_a_retry_of_the_same_menu(self):
  with tempfile.TemporaryDirectory() as folder:
   d=self.ready(folder);d.hook_event_log=Mock();d.menu_context_canceller=Mock()
   r=d.menu_context_active=d.menu_context_pending
   r.update(hook_tick_ms=100)
   d.menu_context_pending=dict(epoch=7,unpublished=True,hook_tick_ms=100)
   d._cancel_closed_menu_context()
   d.menu_context_canceller.assert_called_once_with(r)
   d.hook_event_log.append.assert_not_called()
 def test_first_menu_packet_is_delivered_before_background_cache_read(self):
  with tempfile.TemporaryDirectory() as folder:
   d=self.ready(folder)
   d.menu_context_active=d.menu_context_pending
   d.menu_context_pending.update(hook_tick_ms=111,published_at=time.monotonic())
   d.hook_event_log=Mock();d._windows_tick=Mock(return_value=180)
   d.layer_wake=Mock();d._observe_text_thumbnail=Mock();d._send_menu_event=Mock()
   self.result(folder,menu_phase='reading')
   order=[]
   d._menu_packet=Mock(side_effect=lambda *a:order.append('applied') or True)
   d.layer_context_provider=Mock(side_effect=lambda:order.append('background') or {})
   def wake(delay):
    if not order:
     order.append('watch')
     self.result(folder,menu_phase='basic')
    else:d.stop.set()
   d.layer_wake.wait.side_effect=wake
   with patch('backend.desktop.time.monotonic',return_value=d.menu_context_pending['published_at']):
    d._monitor_layer_context()
   self.assertEqual(order,['watch','applied','background'])
   self.assertEqual(d.layer_wake.follow.call_args_list[0].args,(Path(folder),'menu-context-result.json'))
   self.assertEqual(d.menu_context_pending['applied_phase'],'basic')
   d._menu_packet.assert_called_once()
 def test_menu_priority_ends_on_timeout_preemption_or_other_active_reads(self):
  with tempfile.TemporaryDirectory() as folder:
   for fields,desktop in (({'published_at':9.85},{}),({'applied_phase':'basic'},{}),
                         ({'resume':True},{}),({'hook_tick_ms':0},{}),
                         ({},{'visible':False}),({},{'menu_epoch':8}),({},{'clipboard_epoch':7}),
                         ({},{'layer_move_active':True}),({},{'thumbnail_read':{'id':1}}),
                         ({},{'menu_context_active':None})):
    with self.subTest(fields=fields,desktop=desktop):
     d=self.ready(folder)
     d.menu_context_active=d.menu_context_pending
     d.menu_context_pending.update({'hook_tick_ms':111,'published_at':10.,'deadline':15.,**fields})
     d.__dict__.update(desktop)
     d.layer_wake=Mock()
     with patch('backend.desktop.time.monotonic',return_value=10.):
      self.assertFalse(d._poll_priority_menu())
     d.layer_wake.follow.assert_not_called()
     d.layer_wake.wait.assert_not_called()
 def test_priority_watcher_checks_ready_result_before_waiting_and_honors_expiry(self):
  with tempfile.TemporaryDirectory() as folder:
   d=self.ready(folder);d.layer_wake=Mock()
   d.menu_context_active=d.menu_context_pending
   d.menu_context_pending.update(hook_tick_ms=111,published_at=10.,deadline=10.01)
   d._windows_tick=Mock(return_value=180);d.hook_event_log=Mock()
   with patch('backend.desktop.time.monotonic',return_value=10.):
    self.assertTrue(d._poll_priority_menu())
    self.assertAlmostEqual(d.layer_wake.wait.call_args.args[0],.01)
    d.layer_wake.wait.reset_mock()
    d.layer_wake.follow.side_effect=lambda *a:self.result(folder,menu_phase='completed')
    self.assertFalse(d._poll_priority_menu())
    d.layer_wake.wait.assert_not_called()
    self.assertIsNone(d.menu_context_pending)
   d._menu_message.assert_called_once()
 def test_menu_file_timing_uses_verified_version_and_rejects_clock_skew(self):
  with tempfile.TemporaryDirectory() as folder:
   for delta,expected in ((32,True),(-15,False),(180,False)):
    d=self.ready(folder);d.hook_event_log=Mock();d._windows_tick=Mock(return_value=210)
    d.menu_context_pending.update(hook_tick_ms=110)
    now=int(time.time()*1000)
    self.result(folder,plugin_time_ms=now)
    import os
    ns=(now+delta)*1_000_000
    os.utime(Path(folder)/'menu-context-result.json',ns=(ns,ns))
    with patch('backend.desktop.time.time_ns',return_value=(now+83)*1_000_000):
     d._finish_menu_context()
    timing=d.hook_event_log.append.call_args.kwargs
    self.assertEqual(timing['data_ready_ms'],100)
    self.assertEqual(timing.get('selection_to_file_ms'),32 if expected else None)
    self.assertEqual(timing.get('file_to_poll_ms'),51 if expected else None)
 def test_unchanged_read_marker_skips_delivery_lock_but_respects_deadline(self):
  with tempfile.TemporaryDirectory() as folder:
   d=self.ready(folder);d._send_menu_event=Mock()
   self.result(folder,menu_phase='reading');d._finish_menu_context()
   pending=d.menu_context_pending
   self.assertTrue(pending['acked'])
   with patch.object(d,'_apply_menu_context',wraps=d._apply_menu_context) as apply:
    for _ in range(8):d._finish_menu_context()
    apply.assert_not_called()
    pending['deadline']=time.monotonic()-.1
    d._finish_menu_context()
    apply.assert_called_once()
   self.assertIsNone(d.menu_context_pending);d._menu_message.assert_not_called()
   self.assertEqual(d.menu_context_delivery['phase'],'expired')
 def test_cached_read_marker_must_still_release_closed_or_reopened_menu(self):
  with tempfile.TemporaryDirectory() as folder:
   for change in ({'visible':False},{'menu_epoch':8}):
    d=self.ready(folder)
    self.result(folder,menu_phase='reading');d._finish_menu_context()
    d.__dict__.update(change);d._finish_menu_context()
    self.assertIsNone(d.menu_context_pending)
    self.assertEqual(d.menu_context_delivery['phase'],'closed')
    d._menu_message.assert_not_called()
 def test_menu_path_telemetry_only_accepts_bounded_integers(self):
  with tempfile.TemporaryDirectory() as folder:
   for checks,paths,valid in [(10,5,True),(0,0,True),(21,60000,False),(-1,-1,False),(False,True,False)]:
    d=self.ready(folder);d.hook_event_log=Mock();d._windows_tick=Mock(return_value=210)
    d.menu_context_pending.update(hook_tick_ms=110)
    self.result(folder,timings_ms={'selection_ms':20,'checkpoint_ms':checks,'menu_path_reads':paths})
    d._finish_menu_context()
    fields=d.hook_event_log.append.call_args.kwargs
    self.assertEqual(fields.get('checkpoint_ms'),checks if valid else None)
    self.assertEqual(fields.get('menu_path_reads'),paths if valid else None)
 def test_menu_check_parts_must_add_up_and_exclude_the_acceptance_write(self):
  parts=dict(heartbeat_ms=0,request_ms=4,cancel_ms=6,command_ms=3)
  with tempfile.TemporaryDirectory() as folder:
   for override in ({},{'request_ms':None},{'heartbeat_ms':False},{'cancel_ms':5},
                    {'command_ms':-1,'request_ms':8},{'reading_ack_ms':8},{'reading_ack_ms':True}):
    with self.subTest(override=override):
     d=self.ready(folder);d.hook_event_log=Mock();d._windows_tick=Mock(return_value=210)
     d.menu_context_pending.update(hook_tick_ms=110)
     self.result(folder,timings_ms={'selection_ms':20,'checkpoint_ms':13,'reading_ack_ms':7,**parts,**override})
     d._finish_menu_context()
     fields=d.hook_event_log.append.call_args.kwargs
     self.assertEqual(fields['checkpoint_ms'],13)
     self.assertEqual({k:fields[k] for k in parts if k in fields},{} if parts.keys() & override.keys() else parts)
     self.assertEqual(fields.get('reading_ack_ms'),None if 'reading_ack_ms' in override else 7)
 def test_first_delivery_only_logs_valid_plugin_and_backend_timings(self):
  with tempfile.TemporaryDirectory() as folder:
   for plugin in (0,117,True,-1,60000,{'private':'secret'},None):
    with self.subTest(plugin=plugin):
     d=self.ready(folder);d.hook_event_log=Mock();d._windows_tick=Mock(return_value=1219)
     d.menu_context_pending.update(hook_tick_ms=1000,published_clock=70.0)
     self.result(folder,menu_phase='reading');d._finish_menu_context()
     self.result(folder,menu_phase='basic',timings_ms={'selection_ms':plugin,'raw':'secret'})
     with patch('backend.desktop.time.perf_counter',return_value=70.201), \
       patch('backend.desktop.time.perf_counter_ns',side_effect=(70_199_700_000,70_201_000_000)):
      d._finish_menu_context()
     self.result(folder,menu_phase='completed',timings_ms={'selection_ms':200})
     d._finish_menu_context()
     d.hook_event_log.append.assert_called_once()
     fields=d.hook_event_log.append.call_args.kwargs
     self.assertEqual(fields['after_publish_ms'],201.)
     self.assertEqual(fields['packet_apply_ms'],1.3)
     self.assertGreaterEqual(fields['selection_age_ms'],0)
     if type(plugin) is int and 0<=plugin<60000:self.assertEqual(fields['plugin_selection_ms'],plugin)
     else:self.assertNotIn('plugin_selection_ms',fields)
     self.assertNotIn('secret',str(fields))
 def test_data_ready_is_first_accepted_packet_for_this_trigger_only(self):
  with tempfile.TemporaryDirectory() as folder:
   d=self.ready(folder);d.hook_event_log=Mock()
   d.menu_context_pending.update(hook_tick_ms=1000,published_clock=91.0)
   d._windows_tick=Mock(return_value=1062)
   self.result(folder,menu_phase='reading');d._finish_menu_context()
   self.result(folder,menu_phase='basic');d._menu_message.return_value=0;d._finish_menu_context()
   d.hook_event_log.append.assert_not_called();d._windows_tick.assert_not_called()
   d._menu_message.return_value=1
   with patch('backend.desktop.time.perf_counter',return_value=91.041),patch('backend.desktop.time.time_ns',side_effect=OSError):
    d._finish_menu_context()
   self.result(folder,menu_phase='completed');d._finish_menu_context()
   self.assertEqual(d.menu_context_delivery['data_ready_ms'],62)
   self.assertEqual(d.menu_context_delivery['after_publish_ms'],41.0)
   d._windows_tick.assert_called_once()
   from unittest.mock import ANY
   d.hook_event_log.append.assert_called_once_with('menu.data_ready',epoch=7,hook_tick_ms=1000,
       menu_phase='basic',data_ready_ms=62,after_publish_ms=41.0,attempt=0,
       packet_apply_ms=ANY,selection_age_ms=ANY)
 def test_menu_timer_failure_never_changes_delivery_or_republishes(self):
  with tempfile.TemporaryDirectory() as folder:
   for clock in (Mock(side_effect=OSError()),Mock(return_value=999),Mock(return_value=61000)):
    d=self.ready(folder);d.hook_event_log=Mock();d._windows_tick=clock
    d.menu_context_pending.update(hook_tick_ms=1000)
    self.result(folder);d._finish_menu_context();d._finish_menu_context()
    self.assertIsNone(d.menu_context_pending);d.hook_event_log.append.assert_not_called()
    self.assertEqual(d.menu_layer_context['layer_ids'],[3]);self.assertEqual(d._menu_message.call_count,1)
 def test_input_and_new_menu_epoch_reject_delayed_context(self):
  with tempfile.TemporaryDirectory() as folder:
   d=self.ready(folder);self.result(folder);d.panel_context.current['input_focused']=True;d._finish_menu_context();d._menu_message.assert_not_called()
   d.menu_epoch=8;d._finish_menu_context();self.assertIsNone(d.menu_context_pending);d._menu_message.assert_not_called()
 def test_matching_shape_snapshot_enables_editor_without_reusing_old_pixel_identity(self):
  with tempfile.TemporaryDirectory() as folder:
   d=self.ready(folder);d.menu_layer_context={'layer_ids':[99],'kind':'pixel'}
   shape={'available':True,'vector':True,'revision':'s:1','fill':{'kind':'solid','enabled':True,'rgb':[1,2,3]},'stroke':{'kind':'solid','enabled':False,'rgb':[0,0,0],'width':1},'patterns':[]}
   self.result(folder,kind='shape-fill',shape_editor=shape);d._finish_menu_context();self.assertTrue(d.color_editor_active);self.assertEqual(d.menu_layer_context['layer_ids'],[3])
 def large_shape(self):
  return {'available':True,'vector':True,'revision':'s:1','fill':{'kind':'solid','enabled':True,'rgb':[1,2,3]},
   'stroke':{'kind':'solid','enabled':False,'rgb':[0,0,0],'width':1},'patterns':['图案'*64]*128}
 def packet(self,d):
  import ctypes
  class CopyData(ctypes.Structure):
   _fields_=[('tag',ctypes.c_size_t),('size',ctypes.c_ulong),('data',ctypes.c_void_p)]
  packet=ctypes.cast(d._menu_message.call_args.args[3],ctypes.POINTER(CopyData)).contents
  return packet.size,json.loads(ctypes.string_at(packet.data,packet.size-1))
 def test_maximum_catalog_remains_complete_inside_native_packet_budget(self):
  with tempfile.TemporaryDirectory() as folder:
   d=self.ready(folder);received=[]
   def receive(*args):
    received.append(self.packet(d));return 1
   d._menu_message.side_effect=receive
   self.result(folder,kind='shape-fill',shape_editor=self.large_shape());d._finish_menu_context()
   size,value=received[0]
   self.assertGreater(size,65536);self.assertLessEqual(size,256*1024)
   self.assertEqual(value['shape']['patterns'],self.large_shape()['patterns'])
   self.assertTrue(d.menu_context_delivery['accepted']);self.assertFalse(d.menu_context_delivery['editor_omitted'])
   self.assertIsNone(d.menu_context_pending);self.assertTrue(d.color_editor_active)
 def test_optional_editor_over_budget_keeps_fresh_basic_actions_usable(self):
  with tempfile.TemporaryDirectory() as folder:
   d=self.ready(folder);received=[]
   def receive(*args):received.append(self.packet(d));return 1
   d._menu_message.side_effect=receive
   self.result(folder,kind='shape-fill',shape_editor=self.large_shape())
   with patch('backend.desktop.MAX_CONTEXT_PACKET_BYTES',65536):d._finish_menu_context()
   size,value=received[0]
   self.assertLess(size,65536);self.assertEqual(value['shape'],{'available':False})
   self.assertEqual((value['flags']>>8)&15,15);self.assertEqual((value['flags']>>32)&127,127)
   self.assertFalse(d.color_editor_active);self.assertEqual(d.menu_layer_context['layer_ids'],[3])
   self.assertTrue(d.menu_context_delivery['editor_omitted']);self.assertIsNone(d.menu_context_pending)
 def test_native_rejection_does_not_mark_context_applied_or_replace_target(self):
  with tempfile.TemporaryDirectory() as folder:
   d=self.ready(folder);d.menu_layer_context={'layer_ids':[99]};d._menu_message.return_value=0
   self.result(folder);d._finish_menu_context()
   self.assertEqual(d.menu_layer_context,{'layer_ids':[99]});self.assertIsNotNone(d.menu_context_pending)
   self.assertEqual(d.menu_context_delivery['phase'],'native-rejected');self.assertFalse(d.menu_context_delivery['accepted'])
 def test_basic_capabilities_apply_once_then_matching_paint_can_finish(self):
  with tempfile.TemporaryDirectory() as folder:
   d=self.ready(folder);d.menu_context_pending['deadline']=time.monotonic()+10
   self.result(folder,kind='shape-fill',menu_phase='basic');d._finish_menu_context()
   self.assertEqual(d.menu_layer_context['mask'],15);self.assertFalse(d.color_editor_active)
   d._finish_menu_context();self.assertEqual(d._menu_message.call_count,1)
   self.result(folder,kind='shape-fill',menu_phase='completed');d._finish_menu_context()
   self.assertIsNone(d.menu_context_pending);self.assertEqual(d._menu_message.call_count,2)
 def test_unchanged_result_reuses_file_work_but_not_age_or_input_eligibility(self):
  with tempfile.TemporaryDirectory() as folder:
   d=self.ready(folder);d.menu_context_pending['deadline']=time.monotonic()+10
   d.panel_context.current['input_focused']=True;self.result(folder)
   read=Path.read_text;reads=[]
   def counted(path,*args,**kwargs):reads.append(path);return read(path,*args,**kwargs)
   with patch.object(Path,'read_text',counted):
    d._finish_menu_context();d._finish_menu_context()
    self.assertEqual(len(reads),1);d._menu_message.assert_not_called()
    d.panel_context.current['input_focused']=False
    with patch('backend.layer_context.time.time',return_value=time.time()+3):d._finish_menu_context()
    d._menu_message.assert_not_called()
    d._finish_menu_context();self.assertEqual(d._menu_message.call_count,1)
    self.assertEqual(len(reads),1)
 def test_same_path_with_another_request_requires_a_new_read_and_matching_identity(self):
  with tempfile.TemporaryDirectory() as folder:
   d=self.ready(folder);self.result(folder);d.panel_context.current['input_focused']=True
   read=Path.read_text;reads=[]
   def counted(path,*args,**kwargs):reads.append(path);return read(path,*args,**kwargs)
   with patch.object(Path,'read_text',counted):
    d._finish_menu_context()
    d.menu_context_pending={**d.menu_context_pending,'id':'next'};d.panel_context.current['input_focused']=False
    d._finish_menu_context()
   self.assertEqual(len(reads),2);d._menu_message.assert_not_called()
 def test_cached_preparation_cannot_share_mutable_target_with_native_consumer(self):
  with tempfile.TemporaryDirectory() as folder:
   d=self.ready(folder);self.result(folder,menu_phase='basic');d._finish_menu_context()
   d.menu_layer_context['layer_ids'].append(9)
   self.assertEqual(d._menu_context_file_cache[3][0]['layer_ids'],[3])
 def test_atomic_replacement_with_same_time_and_length_invalidates_cached_result(self):
  import os
  with tempfile.TemporaryDirectory() as folder:
   d=self.ready(folder);d.panel_context.current['input_focused']=True;self.result(folder)
   source=Path(folder)/'menu-context-result.json';stamp=source.stat();d._finish_menu_context()
   replacement=Path(folder)/'next.json';replacement.write_text(source.read_text('utf-8').replace('[3]','[4]'),'utf-8')
   os.utime(replacement,ns=(stamp.st_atime_ns,stamp.st_mtime_ns));os.replace(replacement,source)
   d.panel_context.current['input_focused']=False;d._finish_menu_context()
   self.assertEqual(d.menu_layer_context['layer_ids'],[4])
 def test_accepted_basic_has_bounded_completion_window_without_extending_unaccepted_reads(self):
  with tempfile.TemporaryDirectory() as folder:
   d=self.ready(folder);d.menu_context_pending.update(deadline=110,completion_deadline=130)
   with patch('backend.desktop.time.monotonic',return_value=105):
    self.result(folder,menu_phase='basic');d._finish_menu_context()
   self.assertEqual(d.menu_context_pending['deadline'],130)
   with patch('backend.desktop.time.monotonic',return_value=115):
    self.result(folder,menu_phase='completed');d._finish_menu_context()
   self.assertIsNone(d.menu_context_pending);self.assertEqual(d._menu_message.call_count,2)
   d=self.ready(folder);d.menu_context_pending.update(deadline=110,completion_deadline=130)
   with patch('backend.desktop.time.monotonic',return_value=115):
    self.result(folder,menu_phase='basic');d._finish_menu_context()
   self.assertIsNone(d.menu_context_pending);d._menu_message.assert_not_called()
 def test_enrichment_cannot_switch_the_already_frozen_identity(self):
  with tempfile.TemporaryDirectory() as folder:
   d=self.ready(folder);self.result(folder,menu_phase='basic');d._finish_menu_context()
   self.result(folder,menu_phase='completed',layer_ids=[4]);d._finish_menu_context()
   self.assertEqual(d.menu_layer_context['layer_ids'],[3]);self.assertIsNone(d.menu_context_pending)
   self.assertEqual(d._menu_message.call_count,1)
 def test_accepted_read_waits_for_first_snapshot_without_enabling_or_renewing(self):
  with tempfile.TemporaryDirectory() as folder:
   d=self.ready(folder);d.menu_context_pending.update(deadline=110,completion_deadline=130)
   for changes in ({'session':'old'},{'menu_request_id':'old'},{'schema':2}):
    with patch('backend.desktop.time.monotonic',return_value=105):
     self.result(folder,menu_phase='reading',**changes);d._finish_menu_context()
    self.assertEqual(d.menu_context_pending['deadline'],110)
   for now in (105,115,129):
    with patch('backend.desktop.time.monotonic',return_value=now):
     self.result(folder,menu_phase='reading');d._finish_menu_context()
    self.assertEqual(d.menu_context_pending['deadline'],130)
    d._menu_message.assert_not_called();self.assertFalse(d.menu_layer_context)
   with patch('backend.desktop.time.monotonic',return_value=129):
    self.result(folder,menu_phase='completed');d._finish_menu_context()
   self.assertEqual(d.menu_layer_context['layer_ids'],[3]);self.assertIsNone(d.menu_context_pending)
   d=self.ready(folder);d.menu_context_pending.update(deadline=130,completion_deadline=130)
   with patch('backend.desktop.time.monotonic',return_value=131):
    self.result(folder,menu_phase='reading');d._finish_menu_context()
   self.assertIsNone(d.menu_context_pending);d._menu_message.assert_not_called()
 def test_slow_current_request_finishes_after_the_old_three_second_limit(self):
  with tempfile.TemporaryDirectory() as folder:
   d=self.ready(folder);d.menu_context_pending['deadline']=time.monotonic()+6
   self.result(folder);d._finish_menu_context();self.assertEqual(d.menu_layer_context['layer_ids'],[3])
 def test_long_lived_shape_draft_is_validated_by_identity_not_menu_age(self):
  from backend.layer_context import require_menu_target
  context={'session':'s','document_id':2,'layer_ids':[3],'kind':'shape-fill','shape_editor':{'available':True},'plugin_time_ms':(time.time()-120)*1000}
  require_menu_target(context,'shape.paint',dict(context))
  with self.assertRaisesRegex(RuntimeError,'已改变'):require_menu_target(context,'shape.paint',{**context,'layer_ids':[4]})
 def test_all_completed_scopes_close_without_selection_reads(self):
  with tempfile.TemporaryDirectory() as folder:
   for scope in ('layers','canvas','generic','home','text'):
    d=self.ready(folder);d.panel_context.current['kind']=scope;d.menu_context_pending=None
    d.hide=Mock();d.menu_context_requester=Mock();d._menu_message.side_effect=lambda hwnd,msg,*a,tolerant=False:0 if msg==0x801c else 1
    d._close_completed_menu();d.hide.assert_called_once_with(restore=True)
    d.menu_context_requester.assert_not_called();self.assertIsNone(d.menu_context_pending)
 def test_slow_result_file_never_holds_window_lock_or_overwrites_reopened_menu(self):
  import threading
  with tempfile.TemporaryDirectory() as folder:
   d=self.ready(folder);self.result(folder)
   entered,release=threading.Event(),threading.Event();read=Path.read_text
   def slow(path,*args,**kwargs):
    if path.name=='menu-context-result.json':
     entered.set()
     if not release.wait(2):raise TimeoutError('test barrier')
    return read(path,*args,**kwargs)
   with patch.object(Path,'read_text',slow):
    worker=threading.Thread(target=d._finish_menu_context);worker.start()
    try:
     self.assertTrue(entered.wait(1))
     acquired=d.window_lock.acquire(blocking=False)
     self.assertTrue(acquired,'Slow file read must not block Caps/open/hide')
     if acquired:
      try:
       d.menu_epoch=8;replacement={'epoch':8,'unpublished':True,'deadline':time.monotonic()+3}
       d.menu_context_pending=replacement
      finally:d.window_lock.release()
    finally:release.set();worker.join(2)
   self.assertFalse(worker.is_alive());self.assertIs(d.menu_context_pending,replacement)
   d._menu_message.assert_not_called()
 def test_hover_return_queues_once_and_waits_for_completed_fresh_snapshot(self):
  with tempfile.TemporaryDirectory() as folder:
   d=self.ready(folder);d.hide=Mock();d.menu_context_requester=Mock();d._menu_message.side_effect=lambda hwnd,msg,*a,tolerant=False:2 if msg==0x801c else 1
   d._close_completed_menu();d._close_completed_menu()
   self.assertTrue(d.menu_context_pending['hover_return']);d.hide.assert_not_called()
   request={'id':'test','session':'s','folder':Path(folder),'epoch':7,'deadline':time.monotonic()+10}
   d.menu_context_requester=Mock(return_value=request);d._publish_menu_context();d._publish_menu_context()
   d.menu_context_requester.assert_called_once_with(7);self.assertTrue(d.menu_context_pending['hover_return'])
   d._menu_message.reset_mock();self.result(folder,menu_phase='basic');d._finish_menu_context();d._menu_message.assert_not_called()
   self.result(folder,menu_phase='completed');d._finish_menu_context()
   self.assertEqual(d.menu_epoch,8);self.assertEqual(d.menu_layer_context['layer_ids'],[3]);self.assertIsNone(d.menu_context_pending)
   d.hide.assert_not_called()
 def test_hover_return_rejects_stale_result_closed_menu_and_input_guard(self):
  with tempfile.TemporaryDirectory() as folder:
   for condition in ('stale','closed','guard','input'):
    d=self.ready(folder);d.menu_context_pending['hover_return']=True
    self.result(folder,menu_phase='completed',plugin_time_ms=(time.time()-4)*1000 if condition=='stale' else time.time()*1000)
    if condition=='closed':d.visible=False
    if condition=='guard':d.preview_input_guard={'release':True}
    if condition=='input':d.panel_context.current['input_focused']=True
    d._finish_menu_context();d._menu_message.assert_not_called();self.assertEqual(d.menu_epoch,7)
 def test_completion_close_waits_for_native_result_and_preview_guard(self):
  with tempfile.TemporaryDirectory() as folder:
   d=self.ready(folder);d.hide=Mock();d._menu_message.return_value=0
   d._close_completed_menu();d.hide.assert_not_called()
   d._menu_message.side_effect=lambda hwnd,msg,*a,tolerant=False:0 if msg==0x801c else 1;d.preview_input_guard={'release':True}
   d._close_completed_menu();d.hide.assert_not_called()
   d.preview_input_guard=None;d.mask_preview=SimpleNamespace(closed=False)
   d._close_completed_menu();d.hide.assert_not_called()
   d.mask_preview.closed=True;d._close_completed_menu();d.hide.assert_called_once_with(restore=True)
 def test_hidden_or_foreign_feedback_never_reopens_or_activates(self):
  with tempfile.TemporaryDirectory() as folder:
   d=self.ready(folder);d.hide=Mock();d.visible=False
   d._close_completed_menu();d.hide.assert_not_called();d._menu_message.assert_not_called()
   d.visible=True;d._scope.return_value=False;d._close_completed_menu();d.hide.assert_called_once_with(restore=False)
 def test_clipboard_chooser_cancels_old_menu_read_and_blocks_delayed_completion(self):
  with tempfile.TemporaryDirectory() as folder:
   d=self.ready(folder);request=d.menu_context_pending;d.menu_context_active=request
   d.clipboard_workspace=Mock(return_value=120);d.menu_context_canceller=Mock();d.hide=Mock()
   d._activate_held_menu=Mock()
   self.assertEqual(d.clipboard_chooser.__wrapped__.__wrapped__(d,120,7),7)
   d._activate_held_menu.assert_called_once()
   self.assertIsNone(d.menu_context_pending)
   d._cancel_closed_menu_context();d.menu_context_canceller.assert_called_once_with(request)
   d._close_completed_menu();d.hide.assert_not_called();d._menu_message.assert_not_called()
 def test_clipboard_preflight_preserves_the_current_menu_read(self):
  with tempfile.TemporaryDirectory() as folder:
   d=self.ready(folder);request=d.menu_context_pending;d.require_action_focus=Mock();d.target=120
   d.menu_context_active=request;d.menu_context_canceller=Mock()
   self.assertEqual(d.clipboard_workspace(),120)
   self.assertIs(d.menu_context_pending,request)
   d._cancel_closed_menu_context();d.menu_context_canceller.assert_not_called()
 def test_retired_resume_snapshot_is_dropped_without_epoch_or_host_read(self):
  with tempfile.TemporaryDirectory() as folder:
   d=self.ready(folder);d.menu_context_pending['resume']=True;self.result(folder)
   d._finish_menu_context();self.assertIsNone(d.menu_context_pending);self.assertEqual(d.menu_epoch,7)
   d._menu_message.assert_not_called()
   d.menu_context_pending={'epoch':7,'unpublished':True,'resume':True};d.menu_context_requester=Mock()
   d._publish_menu_context();d.menu_context_requester.assert_not_called();self.assertIsNone(d.menu_context_pending)

 def test_busy_caps_wake_uses_fresh_basic_and_keeps_optional_followup_in_new_epoch(self):
  with tempfile.TemporaryDirectory() as folder:
   d=self.ready(folder);d.hide=Mock();d.menu_context_requester=Mock();d.hold_active=True
   d._menu_message.side_effect=lambda hwnd,msg,*a,tolerant=False:1
   d._close_completed_menu();d._close_completed_menu()
   self.assertTrue(d.menu_context_pending['busy_wake']);d.hide.assert_not_called()
   request={'id':'test','session':'s','folder':Path(folder),'epoch':7,'deadline':time.monotonic()+10}
   d.menu_context_requester=Mock(return_value=request);d._publish_menu_context();d._publish_menu_context()
   d.menu_context_requester.assert_called_once_with(7)
   d._menu_message.reset_mock();self.result(folder,menu_phase='basic');d._finish_menu_context()
   self.assertEqual(d.menu_epoch,8);self.assertFalse(d.hold_active)
   self.assertIs(d.menu_context_pending,request);self.assertEqual(request['epoch'],8)
   self.assertFalse(request.get('busy_wake'));self.assertEqual(request['applied_phase'],'basic')
   d._menu_message.reset_mock();self.result(folder,menu_phase='completed');d._finish_menu_context()
   self.assertEqual(d.menu_epoch,8);self.assertIsNone(d.menu_context_pending);d.hide.assert_not_called()

 def test_canvas_busy_reopen_delivers_solid_once_without_opening_the_shape_editor(self):
  with tempfile.TemporaryDirectory() as folder:
   d=self.ready(folder);d.hide=Mock();d.panel_context.current['kind']='canvas'
   request=d.menu_context_pending;d.menu_context_requester=Mock(return_value=request)
   d._close_completed_menu();d._close_completed_menu();d._publish_menu_context()
   d.menu_context_requester.assert_called_once_with(7)
   self.assertTrue(request['canvas_read']);self.assertTrue(request['busy_wake'])
   d._menu_message.reset_mock()
   self.result(folder,menu_phase='basic',kind='shape-fill',quick_mask=2)
   d._finish_menu_context();d._finish_menu_context()
   self.assertEqual(d.menu_epoch,8);self.assertEqual(d._menu_message.call_count,1)
   d.layer_context_provider=Mock()
   d.require_menu_layer_target('layer.solid',{'session':'s','document_id':2,'layer_ids':[3]})
   self.result(folder,kind='shape-fill',shape_editor=self.large_shape())
   d._finish_menu_context();self.assertFalse(d.color_editor_active)
   self.assertEqual(d.menu_epoch,8);self.assertIsNone(d.menu_context_pending);d.hide.assert_not_called()

 def test_canvas_read_never_crosses_panels_or_accepts_shape_hover_return(self):
  with tempfile.TemporaryDirectory() as folder:
   d=self.ready(folder);d.menu_context_pending['canvas_read']=True
   self.result(folder);d._finish_menu_context();d._menu_message.assert_not_called()
   d.panel_context.current['kind']='canvas';d._finish_menu_context()
   self.assertEqual(d.menu_epoch,7);self.assertEqual(d.menu_layer_context['quick_mask'],127)
   d._menu_message.side_effect=[1,2];d.menu_context_requester=Mock()
   d._close_completed_menu();self.assertIsNone(d.menu_context_pending)

 def test_busy_caps_wake_guard_closed_stale_or_new_epoch_never_applies(self):
  with tempfile.TemporaryDirectory() as folder:
   for condition in ('guard','closed','stale','epoch','input'):
    d=self.ready(folder);d.menu_context_pending['busy_wake']=True
    self.result(folder,menu_phase='basic',plugin_time_ms=(time.time()-4)*1000 if condition=='stale' else time.time()*1000)
    if condition=='guard':d.preview_input_guard={'active':True}
    if condition=='closed':d.visible=False
    if condition=='epoch':d.menu_epoch=8
    if condition=='input':d.panel_context.current['input_focused']=True
    d._finish_menu_context();d._menu_message.assert_not_called()

class NativeDialogWaitTests(unittest.IsolatedAsyncioTestCase):
 async def test_style_wait_has_no_generic_write_timeout_and_never_replays(self):
  import asyncio,threading
  from backend.photoshop_bridge import PhotoshopBridge
  with tempfile.TemporaryDirectory() as folder:
   bridge=PhotoshopBridge(task_history=Path(folder)/'tasks.json');bridge.operation_timeout=.1
   bridge._capture_target=lambda:{'document_id':1,'active_layer_id':2,'layer_ids':[2]}
   release=threading.Event();calls=[]
   def write(action):calls.append(action);release.wait(3);return '{"verified":true,"cancelled":true}'
   bridge._execute=write
   task=asyncio.create_task(bridge.execute('editStyle'))
   try:
    await asyncio.sleep(.2);self.assertFalse(task.done());self.assertTrue(bridge.busy)
    with self.assertRaises(RuntimeError):await bridge.execute('pasteStyle')
    release.set();result=await task;self.assertIn('已取消',result['message']);self.assertEqual(calls,['editStyle']);self.assertFalse(bridge.busy)
   finally:release.set();await bridge.close()
 async def test_dialog_api_acknowledges_without_waiting_and_refuses_duplicates(self):
  import asyncio
  from unittest.mock import AsyncMock
  from backend.main import Application
  from backend.uxp_bridge import UxpBridge
  release=asyncio.Event()
  async def dialog(action,args):await release.wait();return {'message':'cancelled'}
  bridge=Mock(spec=UxpBridge);bridge.busy=False
  app=SimpleNamespace(bridge=bridge,operation_lock=asyncio.Lock(),_dialog_tasks=set(),dispatch=AsyncMock(side_effect=dialog))
  reply=await Application.dispatch(app,'action.execute',{'name':'editStyle'})
  self.assertIn('正在打开',reply['message']);self.assertEqual(len(app._dialog_tasks),1)
  with self.assertRaises(RuntimeError):await Application.dispatch(app,'action.execute',{'name':'editStyle'})
  workers=list(app._dialog_tasks);release.set();await asyncio.gather(*workers);await asyncio.sleep(0)
  self.assertFalse(app._dialog_tasks);app.dispatch.assert_awaited_once()
