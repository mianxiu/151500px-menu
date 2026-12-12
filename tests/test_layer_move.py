import asyncio
import copy
import json
import sys
import tempfile
import threading
import time
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import AsyncMock, Mock, patch

from backend.commands import validate_command
from backend.layer_context import unavailable
from backend.layer_move import LayerMoveManager
from backend.settings import DEFAULTS, Settings, validate


def selection(doc, *layers, session='s'):
    return dict(session=session, document_id=doc, layer_ids=sorted(layers), active_layer_id=layers[0])


def view(target, source, before=True, after=True):
    return dict(target=target, source_ids=source, target_name='B', can_before=before, can_after=after,
                reason_before='' if before else 'locked', reason_after='' if after else 'background')


class MoveSettingsTests(unittest.TestCase):
    def test_default_conflicts_and_explicit_disable(self):
        for assigned, expected in [(' CAPSLOCK+X ', ''), ('ctrl+f9', 'capslock+x')]:
            data=copy.deepcopy(DEFAULTS)
            del data['shortcuts']['cutMove']
            data['shortcuts']['editStyle']=assigned
            self.assertEqual(validate(data)['shortcuts']['cutMove'],expected)
            with tempfile.TemporaryDirectory() as temp:
                path=Path(temp)/'settings.json'
                path.write_text(json.dumps(data),encoding='utf-8')
                self.assertEqual(Settings(path).get()['shortcuts']['cutMove'],expected)
        data=copy.deepcopy(DEFAULTS)
        data['shortcuts']['cutMove']=''
        self.assertEqual(validate(data)['shortcuts']['cutMove'],'')

    def test_move_parameter_validation(self):
        params={'source_ids':[1],'target_ids':[2],'placement':'after'}
        self.assertEqual(validate_command('layer.moveToTarget',params).channel,'uxp-local-files')
        for wrong in [dict(source_ids=[]),dict(source_ids=[True]),dict(target_ids=[2,2]),dict(target_ids=list(range(1,514))),dict(placement='inside'),dict(extra=0)]:
            with self.assertRaises(ValueError):validate_command('layer.moveToTarget',{**params,**wrong})


class LayerMoveTests(unittest.IsolatedAsyncioTestCase):
    def setUp(self):
        bridge=Mock(busy=False,_queue=[])
        bridge.execute_layer_move=AsyncMock(return_value={'result':'{"verified":true,"count":1}'})
        self.desktop=Mock(visible=False,layer_move_active=False,photoshop_foreground=True,photoshop_absent=False,
                          settings={'enabled':True})
        self.desktop.clipboard_workspace.return_value=123
        self.desktop.layer_move_mark_workspace.return_value=(123,101,2,130,8)
        self.app=SimpleNamespace(bridge=bridge,desktop=self.desktop,require_uxp_enabled=lambda:None,
            updating=False,closing=False,photoshop_launcher=Mock(active=False),stability=Mock(active=False),
            operation_lock=asyncio.Lock(),panel_lock=asyncio.Lock())
        self.manager=LayerMoveManager(self.app)
        self.markView=view(selection(7,1,6),[1])
        self.desktop.layer_context={**self.markView['target'],'plugin_time_ms':time.time()*1000}
        self.targetView=view(selection(7,4),[1],after=False)

    async def mark(self):
        self.app.bridge.transport.call.return_value={'layer_move':self.markView}
        await self.manager.mark()

    async def asyncTearDown(self):
        self.manager.clear()
        if self.manager.monitor:await self.manager.monitor

    async def test_mark_rearm_cancel_and_only_matching_click_dispatches(self):
        await self.mark()
        event=self.desktop._send_menu_event.call_args.args[0]
        self.assertEqual((event['count'],event['source_count'],event['source_name']),(1,2,''))
        epoch=self.manager.epoch
        self.assertTrue(self.desktop.layer_move_active)
        self.assertEqual(self.desktop.layer_move_binding,(123,epoch))
        self.assertEqual(self.manager.sources,[1])
        self.manager.publish_target(self.targetView)
        await self.manager.execute(dict(epoch=epoch-1,target_ids=[4],placement='before'))
        await self.manager.execute(dict(epoch=epoch,target_ids=[5],placement='before'))
        with self.assertRaisesRegex(RuntimeError,'background'):
            await self.manager.execute(dict(epoch=epoch,target_ids=[4],placement='after'))
        self.app.bridge.execute_layer_move.assert_not_awaited()
        self.manager.publish_target(self.markView)
        self.assertIsNone(self.manager.target)
        await self.mark()
        self.assertGreater(self.manager.epoch,epoch)
        self.manager.publish_target(self.targetView)
        self.desktop.layer_context={**self.targetView['target'],'plugin_time_ms':time.time()*1000}
        await self.manager.execute(dict(epoch=self.manager.epoch,target_ids=[4],placement='before'))
        self.app.bridge.execute_layer_move.assert_awaited_once()
        self.desktop.clipboard_feedback.assert_not_called()
        self.assertFalse(self.desktop.layer_move_active)
        self.assertEqual(self.desktop.layer_move_binding,(0,0))
        self.assertIsNone(self.desktop.layer_move_wake)

    async def test_source_hint_uses_only_the_original_mark_read(self):
        self.markView=view(selection(7,1),[1])
        self.desktop.layer_context={**self.markView['target'],'plugin_time_ms':time.time()*1000}
        await self.mark()
        event=self.desktop._send_menu_event.call_args.args[0]
        self.assertEqual((event['source_count'],event['source_name']),(1,'B'))
        self.manager.publish_target(self.targetView)
        self.manager.retire_target()
        self.assertNotIn('source_count',self.desktop._send_menu_event.call_args.args[0])
        self.app.bridge.transport.call.assert_called_once()

    async def test_layer_publication_wakes_current_mark_without_poll_timeout(self):
        await self.mark()
        stale=self.desktop.layer_move_wake
        await self.mark()
        self.app.bridge.transport.call.return_value={'layer_move':self.targetView}
        self.desktop.layer_context={**self.targetView['target'],'plugin_time_ms':time.time()*1000}
        stale()
        await asyncio.sleep(0)
        self.assertIsNone(self.manager.target)
        self.desktop.layer_move_wake()
        await asyncio.wait_for(self.wait_for(lambda:self.manager.target==self.targetView['target']),.1)

    async def wait_for(self,predicate):
        async def ready():
            while not predicate():await asyncio.sleep(.005)
        await asyncio.wait_for(ready(),.8)

    async def published_choice(self):
        self.desktop.layer_context={**self.markView['target'],'plugin_time_ms':time.time()*1000}
        await self.mark()
        self.desktop.target=123
        self.desktop.menu_epoch=9
        self.desktop.layer_move_choice_window.return_value=True
        self.desktop.input_focus.tick.return_value=10070
        self.app.bridge.transport.call.return_value={'layer_move':self.targetView}
        self.desktop.layer_move_click_workspace.return_value=({'root':123,'focus':128,'epoch':7},
                                                              (500,(7,11),(123,41,'start',15),201))
        self.desktop.layer_context={**self.targetView['target'],'plugin_time_ms':time.time()*1000,
                                    'locked':False,'background':False,'same_parent':True}
        await self.wait_for(lambda:self.manager.target==self.targetView['target'])
        choice={'hwnd':565,'pressed':10001,'released':10047,'native':{
            'root':123,'focus':128,'layout':201,'pid':41,'thread':15,'down':10000,'observed':10020,'up':10046}}
        click={'epoch':self.manager.epoch,'target_ids':self.targetView['target']['layer_ids'],'placement':'before','choice':choice}
        return click,self.desktop.layer_context

    async def test_explicitly_unavailable_cache_preserves_visible_choice_until_exact_refresh(self):
        click,proved=await self.published_choice()
        target=self.manager.target
        self.desktop._send_menu_event.reset_mock()
        self.desktop.layer_context=unavailable()
        await self.wait_for(lambda:self.manager.context_gap_deadline>0)
        self.assertEqual(self.manager.target,target)
        self.desktop._send_menu_event.assert_not_called()
        ticket=self.desktop.layer_move_click_workspace.return_value
        preflight=asyncio.Event()
        guard_calls=[]
        running_loop=asyncio.get_running_loop()
        def checked_focus(owner,epoch,previous=None,*,choice=None):
            guard_calls.append((owner,epoch,previous,choice,self.app.operation_lock.locked()))
            if previous is None:running_loop.call_soon_threadsafe(preflight.set)
            return ticket
        self.desktop.layer_move_click_workspace.side_effect=checked_focus
        async def write(frozen,params,guard):
            self.assertEqual(frozen,target)
            self.assertTrue(self.app.operation_lock.locked())
            await guard(frozen)
            return {'result':'{"verified":true,"count":1}'}
        self.app.bridge.execute_layer_move.side_effect=write
        click_task=asyncio.create_task(self.manager.execute(click,9))
        await asyncio.wait_for(preflight.wait(),.2)
        await self.wait_for(lambda:not self.manager.observation_lock.locked())
        self.assertFalse(self.app.operation_lock.locked())
        self.app.bridge.execute_layer_move.assert_not_awaited()
        self.desktop.layer_context={**proved,'plugin_time_ms':time.time()*1000}
        await asyncio.wait_for(click_task,.6)
        self.app.bridge.execute_layer_move.assert_awaited_once()
        self.assertEqual(guard_calls,[(123,9,None,click['choice'],False),
                                     (123,9,ticket,None,True),(123,9,ticket,None,True)])

    async def test_cache_window_declines_click_without_its_owned_native_press(self):
        click,_=await self.published_choice()
        self.desktop.layer_context=unavailable()
        for choice in ({**click['choice'],'native':None},
                       {**click['choice'],'native':{**click['choice']['native'],'root':778}},
                       {**click['choice'],'released':10015}):
            await self.manager.execute({**click,'choice':choice},9)
        self.desktop.layer_move_choice_window.return_value=False
        await self.manager.execute(click,9)
        self.desktop.layer_move_click_workspace.assert_not_called()
        self.app.bridge.execute_layer_move.assert_not_awaited()

    async def test_monitor_retires_the_marker_when_the_gap_expires(self):
        click,_=await self.published_choice()
        self.desktop.layer_context=unavailable()
        with patch('backend.layer_move.CONTEXT_GAP_SECONDS',.15):
            await self.manager.execute(click,9)
            await self.wait_for(lambda:self.manager.target is None)
        self.app.bridge.execute_layer_move.assert_not_awaited()
        self.assertIsNone(self.manager.target_context)
        self.assertEqual(self.manager.context_gap_deadline,0.)

    async def test_gap_wakes_and_refuses_each_definite_document_selection_and_permission_change(self):
        variants=(
            dict(session='other'),
            dict(document_id=19),
            dict(layer_ids=[12],active_layer_id=12),
            dict(kind='none',layer_ids=[],active_layer_id=None),
            dict(locked=True),
            dict(background=True),
            dict(same_parent=False),
        )
        for changed in variants:
            with self.subTest(changed=changed):
                click,proved=await self.published_choice()
                self.desktop.layer_context=unavailable()
                task=asyncio.create_task(self.manager.execute(click,9))
                await self.wait_for(lambda:self.desktop.layer_move_click_workspace.called)
                self.desktop.layer_context={**proved,**changed,'plugin_time_ms':time.time()*1000}
                await asyncio.wait_for(task,.6)
                self.app.bridge.execute_layer_move.assert_not_awaited()
                self.manager.clear()
                self.desktop.layer_move_click_workspace.reset_mock()
                self.desktop.layer_context={**self.markView['target'],'plugin_time_ms':time.time()*1000}

    async def test_gap_rejects_native_ticket_focus_drift_and_changed_active_multiselection(self):
        self.targetView=view(selection(7,4,5),[1],after=False)
        click,proved=await self.published_choice()
        self.desktop.layer_context=unavailable()
        wrong={**click['choice']['native'],'focus':202}
        await self.manager.execute({**click,'choice':{**click['choice'],'native':wrong}},9)
        self.app.bridge.execute_layer_move.assert_not_awaited()
        self.desktop.layer_move_click_workspace.reset_mock()
        task=asyncio.create_task(self.manager.execute(click,9))
        await self.wait_for(lambda:self.desktop.layer_move_click_workspace.called)
        self.desktop.layer_context={**proved,'active_layer_id':5,'plugin_time_ms':time.time()*1000}
        await asyncio.wait_for(task,.6)
        self.app.bridge.execute_layer_move.assert_not_awaited()

    async def test_gap_never_resolves_after_losing_foreground_or_raw_stale_cache(self):
        click,proved=await self.published_choice()
        self.desktop.layer_context=unavailable()
        task=asyncio.create_task(self.manager.execute(click,9))
        await self.wait_for(lambda:self.desktop.layer_move_click_workspace.called)
        self.app.bridge._observe_transport.return_value=(None,{'session':'s','plugin_time_ms':time.time()*1000})
        self.desktop.photoshop_foreground=False
        self.desktop.layer_context={**proved,'plugin_time_ms':time.time()*1000}
        await asyncio.wait_for(task,.6)
        self.app.bridge.execute_layer_move.assert_not_awaited()
        self.desktop.photoshop_foreground=True
        await self.wait_for(lambda:not self.desktop.layer_move_active)
        self.manager.publish_target(self.targetView)
        self.assertIsNone(self.manager.target)
        # Losing foreground ends the old gesture. Verify stale data separately
        # against a newly armed gesture and its own click identity.
        click,proved=await self.published_choice()
        self.desktop.layer_move_click_workspace.reset_mock()
        self.desktop.layer_context={**proved,'plugin_time_ms':time.time()*1000-2001}
        self.manager.publish_target(self.targetView)
        await self.manager.execute(click,9)
        self.desktop.layer_move_click_workspace.assert_not_called()
        self.app.bridge.execute_layer_move.assert_not_awaited()

    async def test_click_refreshes_before_write_lock_and_checks_ticket_until_dispatch(self):
        from backend.desktop import Desktop
        await self.mark()
        self.manager.publish_target(self.targetView)
        target=self.targetView['target']
        self.desktop.layer_context={**target,'plugin_time_ms':time.time()*1000}
        self.desktop.menu_epoch=9
        self.desktop.target=123
        self.desktop.hwnd=311
        self.desktop.window_lock=threading.RLock()
        self.desktop.gui.GetForegroundWindow.return_value=123
        self.desktop._workspace_root.return_value=123
        source=self.desktop.input_focus
        source.native_epoch=33
        source.snapshot.return_value=(11,0,False,None)
        source.native_sample.return_value={'workspace':True,'state':'unknown','root':123,'focus':128,
                                           'identity':[123,40,'start',33],'layout':0x08040804}
        source.shortcut_context.return_value={'state':'unknown','root':0,'focus':0,'epoch':33}
        def observe(root,hwnd,epoch,*,timeout):
            self.assertFalse(self.app.operation_lock.locked(),'The input observer declines new reads under the write lock')
            return {'state':'non-input','root':root,'focus':hwnd,'epoch':epoch}
        source.verify_mark_focus.side_effect=observe
        ticket=None;checks=[]
        def focus(owner,epoch,previous=None,*,choice=None):
            nonlocal ticket
            self.assertEqual((owner,epoch),(123,9))
            checks.append((self.app.operation_lock.locked(),previous,choice))
            ticket=Desktop.layer_move_click_workspace(self.desktop,owner,epoch,previous,choice=choice)
            return ticket
        self.desktop.layer_move_click_workspace.side_effect=focus
        async def write(frozen,params,reserved):
            self.assertEqual(frozen,target)
            await reserved(frozen)
            return {'result':'{"verified":true,"count":1}'}
        self.app.bridge.execute_layer_move.side_effect=write
        choice={'hwnd':567,'pressed':1000,'released':1062}
        await self.manager.execute(dict(epoch=self.manager.epoch,target_ids=[4],placement='before',choice=choice),9)
        self.assertEqual(checks,[(False,None,choice),(True,ticket,None),(True,ticket,None)])
        source.verify_mark_focus.assert_called_once_with(123,128,33,timeout=.8)
        self.app.bridge.execute_layer_move.assert_awaited_once()

    async def test_expired_menu_epoch_during_focus_refresh_never_dispatches(self):
        await self.mark()
        self.manager.publish_target(self.targetView)
        self.desktop.layer_context={**self.targetView['target'],'plugin_time_ms':time.time()*1000}
        self.desktop.menu_epoch=9
        def renew(*args,**kwargs):
            self.desktop.menu_epoch=10
            return object()
        self.desktop.layer_move_click_workspace.side_effect=renew
        await self.manager.execute(dict(epoch=self.manager.epoch,target_ids=[4],placement='before'),9)
        self.app.bridge.execute_layer_move.assert_not_awaited()

    async def test_remark_invalidates_an_old_click_while_previous_target_is_reading(self):
        await self.mark()
        self.manager.publish_target(self.targetView)
        old_click=dict(epoch=self.manager.epoch,target_ids=[4],placement='before')
        new_source=view(selection(7,9),[9])
        self.desktop.layer_context={**new_source['target'],'plugin_time_ms':time.time()*1000}
        self.app.bridge.transport.call.return_value={'layer_move':new_source}
        async with self.manager.observation_lock,self.app.operation_lock:
            marking=asyncio.create_task(self.manager.mark())
            await asyncio.sleep(0)
            self.assertFalse(marking.done())
            self.assertEqual(self.manager.sources,[])
            await self.manager.execute(old_click)
            self.app.bridge.execute_layer_move.assert_not_awaited()
        await marking
        self.assertEqual(self.manager.sources,[9])
        self.assertTrue(self.desktop.layer_move_active)

    async def test_remark_refused_during_an_unrelated_write_retires_the_old_marker(self):
        await self.mark()
        self.manager.publish_target(self.targetView)
        old_click=dict(epoch=self.manager.epoch,target_ids=[4],placement='before')
        async with self.app.operation_lock:
            with self.assertRaisesRegex(RuntimeError,'正在执行其他操作'):
                await self.manager.mark()
        await self.manager.execute(old_click)
        self.app.bridge.execute_layer_move.assert_not_awaited()
        self.assertFalse(self.desktop.layer_move_active)

    async def test_mark_refuses_selection_changed_since_shortcut(self):
        self.desktop.layer_context={**selection(7,12),'plugin_time_ms':time.time()*1000}
        with self.assertRaisesRegex(RuntimeError,'选区已改变'):
            await self.mark()
        self.assertFalse(self.desktop.layer_move_active)

    async def test_mark_waits_for_pending_menu_transition_without_locking_host_read(self):
        def inspect(*args, **kwargs):
            self.assertFalse(self.app.panel_lock.locked())
            self.desktop.layer_move_mark_workspace.assert_called_once_with()
            return {'layer_move':self.markView}

        self.app.bridge.transport.call.side_effect=inspect
        async with self.app.panel_lock:
            mark=asyncio.create_task(self.manager.mark())
            await asyncio.sleep(0)
            self.desktop.layer_move_mark_workspace.assert_not_called()
        await mark
        self.assertTrue(self.desktop.layer_move_active)

    async def test_focus_changed_during_read_cannot_arm(self):
        self.desktop.layer_move_mark_workspace.side_effect=[(123,101,2,130,8),RuntimeError('focus changed')]
        with self.assertRaisesRegex(RuntimeError,'focus changed'):await self.mark()
        self.assertFalse(self.desktop.layer_move_active)
        self.app.bridge.transport.call.assert_called_once_with('inspect',layer_move={'mode':'mark'})
        self.app.bridge.execute_layer_move.assert_not_awaited()

    async def test_missing_initial_context_independently_binds_selection(self):
        self.desktop.layer_context=None
        rows=iter([self.markView,self.targetView])
        def inspect(*args, **kwargs):
            self.desktop.layer_move_mark_workspace.assert_called_once_with()
            return {'layer_move':next(rows)}
        self.app.bridge.transport.call.side_effect=inspect
        with self.assertRaisesRegex(RuntimeError,'选区已改变'):await self.manager.mark()
        self.assertEqual(self.app.bridge.transport.call.call_count,2)
        self.assertFalse(self.desktop.layer_move_active)

    async def test_initial_mark_cancelled_before_selection_is_published(self):
        self.desktop.layer_context=None
        self.app.bridge.transport.call.side_effect=lambda *a,**kw:{'layer_move':{'cancelled':True}}
        await self.manager.mark()
        self.app.bridge.transport.call.assert_called_once()
        self.assertFalse(self.manager.arming)
        self.assertFalse(self.desktop.layer_move_active)

    async def test_changed_document_and_stale_session_clear_mark(self):
        await self.mark()
        self.manager.publish_target(view(selection(8,4),[1]))
        self.assertIsNone(self.manager.target)
        self.assertFalse(self.desktop.layer_move_active)
        await self.mark()
        self.manager.publish_target(view(selection(7,4,session='other'),[1]))
        self.assertFalse(self.desktop.layer_move_active)

    async def test_only_destination_selection_survives_the_next_action(self):
        await self.mark()
        for action in ('hold_cancel','hold_release','selectAbove','extendBelow','layer.move.execute'):
            self.manager.before_action(action)
            self.assertTrue(self.desktop.layer_move_active)
        for action in ('hold_begin','toggle','tools.search','copyStyle','moveUp','text.thumbnail','panel.open'):
            await self.mark()
            self.manager.before_action(action)
            self.assertFalse(self.desktop.layer_move_active)

    async def test_other_command_while_arming_cannot_revive_old_mark(self):
        async def interrupted(query):
            self.manager.before_action('hold_begin')
            return self.markView
        self.manager.inspect=interrupted
        await self.mark()
        self.assertFalse(self.desktop.layer_move_active)
        self.assertFalse(self.manager.arming)

    async def test_cancelled_marker_blocks_even_a_matching_destination(self):
        await self.mark()
        self.manager.marker='ticket'
        self.manager.marked_at=time.time()*1000-10
        click=self.ready_click(self.targetView['target'])
        self.assertFalse(self.manager.interrupted(dict(self.desktop.layer_context,move_marker=None,
                                                       plugin_time_ms=self.manager.marked_at-1)))
        self.desktop.layer_context['move_marker']=None
        await self.manager.execute(click)
        self.app.bridge.execute_layer_move.assert_not_awaited()
        self.assertFalse(self.desktop.layer_move_active)

    async def test_rejects_busy_and_does_not_retry_unknown(self):
        await self.mark()
        self.manager.publish_target(self.targetView)
        self.desktop.layer_context={**self.targetView['target'],'plugin_time_ms':time.time()*1000}
        click=dict(epoch=self.manager.epoch,target_ids=[4],placement='before')
        self.app.bridge.busy=True
        with self.assertRaises(RuntimeError):await self.manager.execute(click)
        self.app.bridge.busy=False
        self.app.bridge.execute_layer_move.side_effect=RuntimeError('unknown')
        with self.assertRaisesRegex(RuntimeError,'unknown'):await self.manager.execute(click)
        await self.manager.execute(click)
        self.app.bridge.execute_layer_move.assert_awaited_once()
        self.assertFalse(self.desktop.layer_move_active)

    def ready_click(self, target):
        self.manager.original=selection(target['document_id'],1,session=target['session'])
        self.manager.sources=[1]
        self.manager.owner=123
        self.manager.publish_target(view(target,[1]))
        self.desktop.layer_context={**target,'plugin_time_ms':time.time()*1000}
        return dict(epoch=self.manager.epoch,target_ids=target['layer_ids'],placement='before')

    async def test_busy_uxp_capture_can_clear_cache_but_fresh_mismatch_blocks_write(self):
        from backend.layer_context import unavailable
        from backend.uxp_bridge import UxpBridge
        temp=tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        bridge=self.app.bridge=UxpBridge(task_history=Path(temp.name)/'tasks.json')
        self.addAsyncCleanup(bridge.close)
        bridge.transport=Mock()
        target=selection(66,59,61)
        changed={**selection(66,59,62),'plugin_time_ms':time.time()*1000}
        stale={**changed,'plugin_time_ms':time.time()*1000-3000}
        cleared={**unavailable(),'session':target['session'],'document_id':None,'plugin_time_ms':time.time()*1000}
        known_empty={**cleared,'kind':'none'}
        cases=((None,True),(unavailable(),True),(cleared,True),(stale,True),
               (changed,False),({**changed,'session':'another'},False),(known_empty,False),
               ({**target,'active_layer_id':61,'plugin_time_ms':time.time()*1000},False))
        for cache,allowed in cases:
            with self.subTest(cache=cache,allowed=allowed):
                call=self.ready_click(target)
                bridge.transport.call.reset_mock()
                def exchange(operation,**payload):
                    self.assertTrue(bridge.busy)
                    self.assertTrue(self.app.operation_lock.locked())
                    if operation=='capture':
                        self.desktop.layer_context=({**cache,'plugin_time_ms':time.time()*1000-(3000 if cache is stale else 0)}
                                                    if cache and cache.get('plugin_time_ms') else cache)
                        return {'target':target}
                    self.assertEqual((operation,payload['target'],payload['move']['target_ids']),('set_label',target,[59,61]))
                    return {'result':{'verified':True,'count':1}}
                bridge.transport.call.side_effect=exchange
                if allowed:
                    await self.manager.execute(call)
                    self.assertEqual([call.args[0] for call in bridge.transport.call.call_args_list],['capture','set_label'])
                else:
                    with self.assertRaisesRegex(RuntimeError,'选区已改变'):await self.manager.execute(call)
                    bridge.transport.call.assert_called_once_with('capture')

    async def test_reserved_guard_rejects_wrong_bound_even_with_matching_public_cache(self):
        target=selection(66,59,61)
        dispatched=Mock()
        for wrong in ({'session':'another'},{'document_id':67},{'active_layer_id':61},
                      {'layer_ids':[59,62]},{'layer_ids':[59,59]}):
            with self.subTest(wrong=wrong):
                click=self.ready_click(target)
                async def bridge_call(frozen,params,before_dispatch):
                    await before_dispatch({**frozen,**wrong,'instance_binding':'s'})
                    dispatched()
                self.app.bridge.execute_layer_move.side_effect=bridge_call
                with self.assertRaisesRegex((RuntimeError,ValueError),'已改变|有效文档'):
                    await self.manager.execute(click)
        dispatched.assert_not_called()


class IndependentMarkFocusTests(unittest.TestCase):
    def setUp(self):
        from backend.input_focus import InputFocus
        self.worker=Mock(lock=threading.RLock(),native_epoch=7,serial=3,report={})
        self.worker.mark_probe=(110,112,7,3,threading.Event(),{})
        self.sample=dict(root=110,focus=112,pid=22,workspace=True,blocked=False,
                         state='unknown',identity=[110,22,'creation',19],layout=2052)
        self.worker.native_sample.return_value=self.sample
        self.worker.busy.return_value=False
        self.worker.user.GetAsyncKeyState.return_value=0
        self.tool=self.worker.desktop.read_new_input_tool
        self.tool.return_value={'classID':'moveTool','isModal':False}
        self.row={30002:22,30003:50033,30008:True,30010:True,30022:False,30040:False,
                  30043:False,30046:True,30033:False,30048:True}
        self.worker.accessibility.read.return_value=self.row
        self.read=lambda:InputFocus.complete_mark_probe(self.worker)

    def test_independent_uia_and_new_tool_both_required(self):
        self.read()
        self.tool.assert_called_once_with(self.sample['identity'])
        self.worker.accessibility.read.assert_called_once()
        self.assertEqual(self.worker.mark_probe[-1]['identity'],dict(state='non-input',root=110,focus=112,epoch=7))

    def test_modal_returns_zero_evidence_even_with_old_noninput_state(self):
        self.tool.return_value['isModal']=True
        self.read();self.assertFalse(self.worker.mark_probe[-1])
        self.worker.accessibility.read.assert_not_called()

    def test_edit_field_refused_despite_nonmodal_tool(self):
        self.row[30003]=50004
        self.read();self.assertFalse(self.worker.mark_probe[-1])

    def test_target_changed_while_reading_tool_or_accessibility(self):
        self.worker.native_sample.side_effect=[self.sample,{**self.sample,'focus':114}]
        self.read();self.assertFalse(self.worker.mark_probe[-1])

    def test_pending_tool_read_leaves_mark_probe_unconfirmed(self):
        from backend.input_tool import ToolReadError
        self.tool.side_effect=ToolReadError('previous-read-unconfirmed','上次输入状态读取仍待确认')
        self.read()
        self.assertFalse(self.worker.mark_probe[-1])
        self.worker.accessibility.read.assert_not_called()

class BrowseMoveTests(unittest.IsolatedAsyncioTestCase):
    def setUp(self):
        self.app=SimpleNamespace(desktop=Mock(photoshop_absent=False,photoshop_foreground=True,settings={'enabled':True}),
            operation_lock=asyncio.Lock(),bridge=Mock(busy=False),closing=False)
        self.m=LayerMoveManager(self.app)
        self.m.sources=[1];self.m.original=selection(7,1);self.m.owner=123
        self.m.emit=Mock();self.m.inspect=AsyncMock()
        self.desktop=self.app.desktop
        self.stamp=time.time()*1000-150

    def context(self,id,seq,doc=7):
        return {**selection(doc,id),'plugin_time_ms':self.stamp+seq}

    async def browse(self,rows):
        def tick(_):
            self.desktop.layer_context=next(rows,None)
            if self.desktop.layer_context is None:self.m.epoch+=1
        with patch('backend.layer_move.asyncio.sleep',new=AsyncMock(side_effect=tick)):
            await self.m.watch(self.m.epoch)

    async def test_completed_read_race_waits_for_new_observation_and_keeps_source(self):
        self.m.inspect.side_effect=[{'changed_selection':True},view(selection(7,4),[1])]
        await self.browse(iter([self.context(1,1),self.context(3,2),self.context(3,2),self.context(4,3)]))
        self.assertEqual(self.m.inspect.await_count,2)
        self.assertEqual(self.m.target,selection(7,4));self.assertEqual(self.m.sources,[1])
        self.assertEqual([call.args[0] for call in self.m.emit.call_args_list],['target'])

    async def test_same_session_document_gap_clears_options_and_resumes_mark(self):
        self.m.publish_target(view(selection(7,4),[1]))
        self.m.emit.reset_mock()

        async def inspect(query):
            self.assertIsNone(self.m.target)
            self.assertEqual(self.m.sources,[1])
            self.assertEqual(query,{'mode':'target','session':'s','document_id':7,'source_ids':[1]})
            return view(selection(7,5),[1])

        self.m.inspect.side_effect=inspect
        gap={**self.context(4,1,doc=None),'layer_ids':[],'kind':'none'}
        await self.browse(iter([gap,self.context(5,2)]))
        self.m.inspect.assert_awaited_once()
        self.assertEqual(self.m.target,selection(7,5))
        self.assertEqual([event.args[0] for event in self.m.emit.call_args_list],['waiting','target'])

    async def test_changed_session_clears_mark_even_without_document(self):
        gap={**self.context(4,1,doc=None),'session':'new','layer_ids':[],'kind':'none'}
        await self.browse(iter([gap,self.context(5,2)]))
        self.m.inspect.assert_not_called()
        self.assertEqual(self.m.sources,[])
        self.assertIsNone(self.m.target)

    async def test_missing_document_beyond_bound_clears_mark(self):
        gap={**self.context(4,1,doc=None),'layer_ids':[],'kind':'none'}
        times=Mock(wraps=time,monotonic=Mock(side_effect=[10,10,12.1]))
        with patch('backend.layer_move.time',times):
            await self.browse(iter([gap,gap,self.context(5,2)]))
        self.m.inspect.assert_not_called()
        self.assertEqual(self.m.sources,[])

    async def test_late_target_read_cannot_publish_after_user_chooses_another_row(self):
        def switched(_):
            self.desktop.layer_context=self.context(5,8)
            return view(selection(7,4),[1])
        self.m.inspect.side_effect=switched
        await self.browse(iter([self.context(4,1)]))
        self.m.emit.assert_not_called()
        self.assertIsNone(self.m.target)

    async def test_unknown_read_and_document_change_end_mark_without_new_request(self):
        for outcome in (RuntimeError('unknown'),{'changed_document':True}):
            self.setUp();self.m.inspect.side_effect=[outcome]
            await self.browse(iter([self.context(4,1),self.context(4,2)]))
            self.m.inspect.assert_awaited_once()
            self.assertEqual(self.m.sources,[]);self.assertIsNone(self.m.target)

    async def test_click_rechecks_selection_after_async_focus_check(self):
        self.m.publish_target(view(selection(7,4),[1]))
        self.desktop.layer_context=self.context(4,1)
        self.desktop.visible=False;self.m.workspace=Mock(return_value=123);self.m.ensure_idle=Mock()
        self.desktop.layer_move_click_workspace.side_effect=lambda *args,**kwargs:setattr(self.desktop,'layer_context',self.context(5,2))
        await self.m.execute({'epoch':self.m.epoch,'target_ids':[4],'placement':'before'})
        self.app.bridge.execute_layer_move.assert_not_called()
        self.assertIsNone(self.m.target);self.assertEqual(self.m.sources,[1])


class CutMoveClickFocusTests(unittest.TestCase):
    def setUp(self):
        from backend.desktop import Desktop
        self.desk=Mock(window_lock=threading.RLock(),hwnd=311,menu_epoch=9,target=120,visible=False)
        self.desk.gui.GetForegroundWindow.return_value=120
        self.desk._workspace_root.side_effect=lambda h:120 if h==120 else None
        self.native={'workspace':True,'state':'unknown','root':120,'focus':128,'identity':[120,40,'start',33],'layout':0x08040804}
        self.focus=self.desk.input_focus
        self.focus.native_epoch=33
        self.focus.snapshot.return_value=(11,0,False,None)
        self.focus.native_sample.return_value=self.native
        self.identity={'root':120,'focus':128,'epoch':33}
        self.focus.shortcut_context.return_value={'state':'unknown',**self.identity}
        self.focus.verify_mark_focus.return_value={'state':'non-input',**self.identity}
        self.check=lambda ticket=None,**kwargs:Desktop.layer_move_click_workspace(self.desk,120,9,ticket,**kwargs)

    def test_cached_confirmation_still_requires_live_native_focus(self):
        self.focus.shortcut_context.return_value={'state':'non-input',**self.identity}
        self.check()
        self.focus.verify_mark_focus.assert_not_called()
        self.desk.require_layer_frame.assert_called_once_with(self.identity,accepted={'state':'non-input',**self.identity})

    def test_unknown_is_independently_refreshed_then_reserved_checks_are_native_only(self):
        self.focus.shortcut_context.return_value={'state':'unknown','root':0,'focus':0,'epoch':33}
        ticket=self.check()
        self.assertEqual(self.check(ticket),ticket)
        self.focus.verify_mark_focus.assert_called_once_with(120,128,33,timeout=.8)
        self.desk.require_layer_frame.assert_called_with(self.identity,reserved=True)

    def test_fresh_click_proof_can_finish_after_a_quarter_second(self):
        self.desk.window_lock=threading.Lock()
        accepted={'state':'non-input',**self.identity}

        def refresh(*args,**kwargs):
            self.assertFalse(self.desk.window_lock.locked())
            return accepted

        self.focus.verify_mark_focus.side_effect=refresh
        for elapsed in (.328,.516):
            with self.subTest(elapsed=elapsed),patch('backend.desktop.time.monotonic',side_effect=[10,10+elapsed]):
                ticket=self.check()
                self.assertEqual(ticket[0],self.identity)
        self.assertEqual(self.focus.verify_mark_focus.call_count,2)
        self.assertEqual(self.desk.require_layer_frame.call_count,2)
        self.desk.require_layer_frame.assert_called_with(self.identity,accepted=accepted)

    def test_masked_verdict_consumed_only_for_verified_owned_choice(self):
        choice={'hwnd':567,'pressed':1000,'released':1062}
        self.desk.layer_move_choice_window.return_value=True
        self.focus.layer_move_mouse_focus.return_value={'state':'non-input',**self.identity}
        ticket=self.check(choice=choice)
        self.assertEqual(self.check(ticket),ticket)
        self.desk.layer_move_choice_window.assert_called_once_with(567,120)
        self.focus.layer_move_mouse_focus.assert_called_once_with(self.native,(33,11),567,1000,1062)
        self.focus.verify_mark_focus.assert_not_called()

    def test_native_choice_reservation_rechecks_ime_stamp_before_publication(self):
        choice={'hwnd':567,'pressed':1000,'released':1062,'native':{'observed':1060}}
        accepted={'state':'non-input',**self.identity}
        stamp=(11,9,7,4)
        self.desk.layer_move_choice_window.return_value=True
        self.focus.layer_move_native_focus.return_value=(accepted,stamp)
        self.focus.layer_move_ime_stamp.return_value=stamp
        ticket=self.check(choice=choice)
        self.assertEqual(ticket[2],stamp)
        self.assertEqual(self.check(ticket),ticket)
        self.focus.layer_move_native_focus.assert_called_once_with(self.native,(33,11),choice)
        self.focus.verify_mark_focus.assert_not_called()
        self.focus.layer_move_ime_stamp.return_value=(11,9,7,5)
        with self.assertRaisesRegex(RuntimeError,'输入法状态已改变'):
            self.check(ticket)

    def test_unverified_native_choice_keeps_old_read_only_fallback(self):
        self.desk.layer_move_choice_window.return_value=True
        self.focus.layer_move_native_focus.return_value=None
        self.focus.layer_move_mouse_focus.return_value=None
        self.check(choice={'hwnd':567,'pressed':1000,'released':1062,'native':{'observed':1063}})
        self.focus.verify_mark_focus.assert_called_once_with(120,128,33,timeout=.8)

    def test_invalid_choice_and_missing_masked_verdict_keep_read_only_fallback(self):
        choice={'hwnd':567,'pressed':1000,'released':1062}
        self.desk.layer_move_choice_window.return_value=False
        self.check(choice=choice)
        self.check(choice={**choice,'pressed':True})
        self.focus.layer_move_mouse_focus.assert_not_called()
        self.desk.layer_move_choice_window.return_value=True
        self.focus.layer_move_mouse_focus.return_value=None
        self.check(choice=choice)
        self.assertEqual(self.focus.verify_mark_focus.call_count,3)

    def test_native_choice_window_checks_process_thread_owner_class_and_no_activate(self):
        from backend.desktop import Desktop
        import win32con
        self.desk.layer_move_active=True
        self.desk.process.pid=101
        self.desk.gui.GetWindow.return_value=120
        self.desk.gui.GetClassName.return_value='PhotoshopMenuLayerMove'
        self.desk.gui.GetWindowLong.return_value=win32con.WS_EX_NOACTIVATE
        with patch('win32process.GetWindowThreadProcessId',return_value=(99,101)) as process:
            check=lambda:Desktop.layer_move_choice_window(self.desk,567,120)
            self.assertTrue(check())
            self.desk.gui.GetWindowLong.return_value|=win32con.WS_EX_TRANSPARENT
            self.assertFalse(check())
            self.desk.gui.GetWindowLong.return_value=win32con.WS_EX_NOACTIVATE
            self.desk.gui.GetWindow.return_value=123
            self.assertFalse(check())
            self.desk.gui.GetWindow.return_value=120
            self.desk.gui.GetClassName.return_value='AnotherMenu'
            self.assertFalse(check())
            self.desk.gui.GetClassName.return_value='PhotoshopMenuLayerMove'
            process.side_effect=lambda hwnd:(99,101) if hwnd==311 else (100,101)
            self.assertFalse(check())
            process.side_effect=lambda hwnd:(99,101) if hwnd==311 else (99,102)
            self.assertFalse(check())

    def test_explicit_input_foreign_focus_and_mouse_capture_are_never_retried(self):
        for invalid in ({**self.native,'state':'input'},{**self.native,'blocked':True},
                        {'state':'unknown','foreign_focus':552},{**self.native,'root':450}):
            with self.subTest(invalid=invalid),self.assertRaises(RuntimeError):
                self.focus.native_sample.return_value=invalid
                self.check()
        self.focus.native_sample.return_value=self.native
        self.focus.shortcut_context.return_value={'state':'input',**self.identity}
        with self.assertRaises(RuntimeError):self.check()
        self.focus.verify_mark_focus.assert_not_called()

    def test_foreground_focus_serial_layout_or_epoch_drift_invalidates_refresh(self):
        for changed in ('foreground','focus','epoch','serial','layout','menu'):
            with self.subTest(changed=changed):
                self.setUp()
                def reclassify(*args,**kwargs):
                    if changed=='foreground':self.desk.gui.GetForegroundWindow.return_value=707
                    if changed=='focus':self.focus.native_sample.return_value={**self.native,'focus':129}
                    if changed=='layout':self.focus.native_sample.return_value={**self.native,'layout':0x04090409}
                    if changed=='epoch':self.focus.native_epoch=34
                    if changed=='serial':self.focus.snapshot.return_value=(12,0,False,None)
                    if changed=='menu':self.desk.menu_epoch=10
                    return {'state':'non-input',**self.identity}
                self.focus.verify_mark_focus.side_effect=reclassify
                with patch('backend.desktop.time.monotonic',side_effect=[10,10.516]),self.assertRaises(RuntimeError):self.check()
                self.desk.require_layer_frame.assert_not_called()

    def test_missing_or_late_focus_proof_never_confirms_click(self):
        self.focus.verify_mark_focus.return_value=None
        with self.assertRaisesRegex(RuntimeError,'未确认'):self.check()
        self.focus.verify_mark_focus.return_value={'state':'non-input',**self.identity}
        with patch('backend.desktop.time.monotonic',side_effect=[10,10.8]),self.assertRaisesRegex(RuntimeError,'已过期'):
            self.check()
        self.desk.require_layer_frame.assert_not_called()


class CutMoveFocusTests(unittest.TestCase):
    def setUp(self):
        from backend.desktop import Desktop
        self.enterContext(patch.dict(sys.modules, {'win32api':Mock(GetTickCount=Mock(return_value=1000))}))
        self.desk=Mock(window_lock=threading.RLock(),hwnd=311,menu_epoch=9,target=120,restore_pending=True,
                       menu_tools_active=False,color_editor_active=False,visible=False)
        self.desk.clipboard_workspace.return_value=120
        self.desk._workspace_root.side_effect=lambda h:120 if h==120 else None
        self.desk.gui.GetWindow.return_value=120
        self.fg=311
        self.desk.gui.GetForegroundWindow.side_effect=lambda:self.fg
        self.desk.gui.PostMessage.side_effect=lambda *args:setattr(self,'fg',120)
        self.desk.input_focus.native_epoch=33
        self.desk.input_focus.native_sample.return_value={'workspace':True,'root':120,'focus':128}
        self.desk.input_focus.shortcut_context.return_value={'root':120,'focus':128,'epoch':33,'state':'non-input'}
        self.check=lambda *args:Desktop.layer_move_mark_workspace(self.desk,*args)

    def test_native_handoff_once_and_recheck_without_reactivation(self):
        ticket=self.check()
        self.assertEqual(ticket,(120,311,9,128,33))
        popup,message,target,packet=self.desk.gui.PostMessage.call_args.args
        self.assertEqual((popup,message,target,packet>>32),(311,0x8029,120,9))
        self.assertEqual(self.check(ticket),ticket)
        self.desk.gui.PostMessage.assert_called_once()
        self.assertEqual(self.desk.require_layer_frame.call_count,2)

    def test_hidden_stale_color_editor_does_not_block_cut_move(self):
        self.desk.color_editor_active=True
        self.desk.visible=False
        ticket=self.check()
        self.assertEqual(ticket,(120,311,9,128,33))
        self.assertEqual(self.check(ticket),ticket)
        self.desk.visible=True
        with self.assertRaisesRegex(RuntimeError,'剪切移动的菜单或输入目标已改变'):
            self.check()

    def test_refuse_foreign_foreground_wrong_owner_input_and_stale_epoch(self):
        self.fg=700
        with self.assertRaises(RuntimeError):self.check()
        self.fg=311;self.desk.gui.GetWindow.return_value=999
        with self.assertRaises(RuntimeError):self.check()
        self.fg=120;self.desk.input_focus.shortcut_context.return_value['state']='input'
        with self.assertRaises(RuntimeError):self.check()
        with self.assertRaises(RuntimeError):self.check((120,311,8,128,33))
        self.desk.gui.PostMessage.assert_not_called()

    def test_focus_changes_between_inspection_and_mark(self):
        self.fg=120
        with self.assertRaises(RuntimeError):self.check((120,311,9,129,33))
        self.desk.gui.PostMessage.assert_not_called()

    def test_unknown_requires_matching_independent_read_and_current_guard(self):
        self.fg=120
        ticket=(120,311,9,128,33)
        self.desk.input_focus.shortcut_context.return_value['state']='unknown'
        read=self.desk.input_focus.verify_mark_focus
        read.return_value=None
        with self.assertRaises(RuntimeError):self.check(ticket)
        read.return_value={'state':'non-input','root':120,'focus':128,'epoch':34}
        with self.assertRaises(RuntimeError):self.check(ticket)
        read.return_value={'state':'non-input','root':120,'focus':128,'epoch':33}
        self.assertEqual(self.check(ticket),ticket)
        read.assert_called_with(120,128,33)
        self.desk.require_layer_frame.assert_called_once_with(accepted=read.return_value)
        self.desk.gui.PostMessage.assert_not_called()

    def test_foreground_change_during_independent_read_cannot_arm(self):
        self.fg=120
        self.desk.input_focus.shortcut_context.return_value['state']='unknown'
        def switched(*args):
            self.fg=701
            return {'state':'non-input','root':120,'focus':128,'epoch':33}
        self.desk.input_focus.verify_mark_focus.side_effect=switched
        with self.assertRaises(RuntimeError):self.check((120,311,9,128,33))
        self.desk.require_layer_frame.assert_not_called()

    def test_owner_foreground_precedes_keyboard_focus_handoff(self):
        self.desk.input_focus.native_sample.side_effect=[{'foreign_focus':311},{'foreign_focus':311},{'root':120,'focus':128,'workspace':True}]
        with patch('backend.desktop.time.sleep') as pause:
            self.assertEqual(self.check(),(120,311,9,128,33))
        self.assertEqual(pause.call_count,2)
        self.desk.require_layer_frame.assert_called_once()
        self.desk.gui.PostMessage.assert_called_once()

    def test_foreign_focus_or_input_cannot_complete_handoff(self):
        self.fg=120
        for invalid in ({'foreign_focus':412},{'state':'input','root':120,'focus':128},{'blocked':True},{'root':120,'focus':130}):
            self.desk.input_focus.native_sample.side_effect=[{'foreign_focus':311},invalid]
            with self.subTest(invalid=invalid),patch('backend.desktop.time.sleep'),self.assertRaises(RuntimeError):
                self.check()
        self.desk.require_layer_frame.assert_not_called()

    def test_handoff_refuses_changed_input_epoch_or_expiration(self):
        self.fg=120;self.desk.input_focus.native_sample.return_value={'foreign_focus':311}
        with patch('backend.desktop.time.sleep',side_effect=lambda _:setattr(self.desk.input_focus,'native_epoch',34)):
            with self.assertRaises(RuntimeError):self.check()
        self.desk.input_focus.native_epoch=33
        with patch('backend.desktop.time.monotonic',side_effect=[0,.01,.1,1]),patch('backend.desktop.time.sleep'):
            with self.assertRaises(RuntimeError):self.check()
        self.desk.require_layer_frame.assert_not_called()

    def test_own_popup_return_requires_independent_read_in_new_generation(self):
        new={'root':120,'focus':128,'epoch':34,'state':'non-input'}
        self.desk.gui.IsWindowVisible.return_value=False
        self.desk.input_focus.verify_mark_focus.return_value=new
        def returned(*_):
            self.fg=120
            self.desk.cut_menu_return=(311,120,34)
            self.desk.input_focus.native_epoch=34
            self.desk.input_focus.shortcut_context.return_value=new
        self.desk.gui.PostMessage.side_effect=returned
        self.assertEqual(self.check(),(120,311,9,128,34))
        self.desk.input_focus.verify_mark_focus.assert_called_once_with(120,128,34)
        self.desk.input_focus.verify_mark_focus.reset_mock()
        for wrong,visible in [((312,120,34),False),((311,121,34),False),((311,120,35),False),((311,120,34),True)]:
            self.fg=311
            self.desk.input_focus.native_epoch=33
            self.desk.input_focus.shortcut_context.return_value={**new,'epoch':33}
            self.desk.gui.IsWindowVisible.return_value=visible
            def other(*_):
                returned()
                self.desk.cut_menu_return=wrong
            self.desk.gui.PostMessage.side_effect=other
            with self.subTest(wrong=wrong,visible=visible),self.assertRaises(RuntimeError):self.check()
        self.desk.input_focus.verify_mark_focus.assert_not_called()
