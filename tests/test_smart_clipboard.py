import asyncio
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
from tempfile import TemporaryDirectory
from time import time
from types import SimpleNamespace
import unittest
from unittest.mock import AsyncMock, Mock, patch

from backend.main import Application
from backend.tasks import TaskCancelled
from backend.uxp_bridge import SMART_PASTE, UxpBridge, UxpResultUnknown, UxpTransport
from backend.uxp_recovery import PendingUxp


TARGET = {'session':'s', 'document_id':1, 'active_layer_id':2, 'layer_ids':[2]}


class SmartClipboardMenuTests(unittest.IsolatedAsyncioTestCase):
    def setUp(self):
        desktop = SimpleNamespace(visible=True, menu_epoch=7, hold_active=False,
            clipboard_workspace=Mock(return_value=12), clipboard_chooser=Mock(return_value=7),
            hide_if_epoch=Mock(), clipboard_feedback=Mock(), _send_menu_event=Mock())
        bridge=object.__new__(UxpBridge)
        bridge.busy=False
        bridge.clipboard_protocol=Mock(return_value=((0,3,179),'s'))
        bridge.copy_clipboard=Mock()
        bridge.paste_clipboard=AsyncMock()
        bridge.transport=Mock()
        self.app=SimpleNamespace(desktop=desktop,bridge=bridge,panel_lock=asyncio.Lock(),
            operation_lock=asyncio.Lock(),require_uxp_enabled=Mock(),dispatch=AsyncMock())
        self.desktop=desktop
        self.bridge=bridge

    async def run_action(self,name='copyStyle',**args):
        return await Application.clipboard_action(self.app,name,{'menu_epoch':7,**args})

    async def test_fast_second_key_waits_for_first_verified_source(self):
        import threading
        self.bridge.clipboard_protocol.return_value=((0,3,361),'s')
        for name in ('copyShapeFill','copyStyle'):
            for outcome in ('ok','changed','missing','failed'):
                self.desktop.menu_epoch=7
                loop=asyncio.get_running_loop()
                entered=asyncio.Event()
                ready=threading.Event()
                calls=[]
                def copy(session, selection, before_publish, action_name):
                    before_publish()
                    calls.append(selection)
                    if len(calls)==1:
                        loop.call_soon_threadsafe(entered.set)
                        if not ready.wait(3):raise AssertionError('primary did not resume')
                        if outcome=='failed':raise RuntimeError('missing receipt')
                        return dict(executed=True,verified=True,target=TARGET,count=1,command=selection['direct'],
                                    pair_token='s:clipboard:1' if outcome!='missing' else None)
                    return dict(executed=True,verified=True,target=TARGET,count=1,
                                command='shape.copyFillStyle',text_format=True,text_effects=True)
                self.bridge.copy_clipboard.side_effect=copy
                one=asyncio.create_task(self.run_action(name))
                await asyncio.wait_for(entered.wait(),2)
                two=asyncio.create_task(self.run_action('copyFillStyle'))
                try:
                    await asyncio.sleep(.025)
                    if outcome=='changed':self.desktop.menu_epoch+=1
                finally:
                    ready.set()
                if outcome=='failed':
                    with self.assertRaisesRegex(RuntimeError,'missing receipt'):await one
                else:await one
                await two
                if outcome=='ok':
                    self.assertEqual(calls[1:],[dict(target=TARGET,command='shape.copyFillStyle',cache_token='s:clipboard:1')])
                    self.desktop.clipboard_feedback.assert_called_with(12,'已复制文字样式和图层效果')
                else:self.assertEqual(len(calls),1)
                self.assertIsNone(getattr(self.app,'_clipboard_primary',None))
                self.assertFalse(self.app.operation_lock.locked())

    async def test_direct_copy_closes_only_after_read_result(self):
        def copy(session, before_publish):
            self.assertTrue(self.app.operation_lock.locked())
            self.assertEqual(session,'s')
            before_publish()
            self.desktop.hide_if_epoch.assert_not_called()
            return {'executed':True,'command':'copyStyle','target':TARGET}
        self.bridge.copy_clipboard.side_effect=copy
        await self.run_action()
        self.bridge.copy_clipboard.assert_called_once()
        self.bridge.transport.call.assert_not_called()
        self.app.dispatch.assert_not_awaited()
        self.desktop.clipboard_chooser.assert_not_called()
        self.desktop.hide_if_epoch.assert_called_once_with(7)
        self.desktop.clipboard_feedback.assert_called_once_with(12,'已复制图层样式')

    async def test_text_brush_feedback_and_shortcut_mode(self):
        self.desktop.note_clipboard_command=Mock()
        self.bridge.clipboard_protocol.return_value=((0,3,353),'s')
        self.bridge.copy_clipboard.return_value={'executed':True,'verified':True,'command':'shape.copyFill',
            'count':1,'text_format':True,'last_paste_command':'text.format','target':TARGET}
        await self.run_action('copyShapeFill')
        self.assertEqual(self.bridge.copy_clipboard.call_args.args,('s',{'direct':'shape.copyFill'}))
        self.desktop.note_clipboard_command.assert_called_once_with('text.format')
        self.desktop.clipboard_feedback.assert_called_with(12,'已复制文字样式')
        self.bridge.layer_context={'session':'s','document_id':1}
        self.bridge.paste_clipboard.return_value={'target':{**TARGET,'layer_ids':[2,3]},
            'result':json.dumps({'executed':True,'verified':True,'command':'pasteStyle','text_format':True,'count':2})}
        await self.run_action('pasteStyle')
        self.desktop.clipboard_feedback.assert_called_with(12,'已粘贴文字样式到 2 个图层')
        self.app.dispatch.assert_not_awaited()

    async def test_empty_does_not_take_over_the_existing_menu_read(self):
        self.bridge.copy_clipboard.return_value={'commands':[],'target':TARGET}
        await self.run_action()
        self.desktop.clipboard_chooser.assert_not_called()
        self.desktop.hide_if_epoch.assert_not_called()
        self.app.dispatch.assert_not_awaited()

    async def test_cached_ring_selection_uses_exact_option_and_original_target(self):
        token='s:clipboard:3'
        commands=['shape.copyFill','copyStyle']
        self.bridge.copy_clipboard.return_value={'commands':commands,'cache_token':token,'target':TARGET}
        await self.run_action()
        self.desktop.clipboard_chooser.assert_called_once_with(12,7)
        await self.run_action('clipboard.choice',menu_epoch=6,params={'command':'shape.copyFill'})
        self.assertEqual(self.app._clipboard_choice['cache_token'],token)
        def hide(epoch):
            self.assertEqual(epoch,7)
            self.desktop.visible=False

        def copy(session, selection, before_publish):
            self.assertFalse(self.desktop.visible)
            before_publish()
            return {'executed':True,'command':'shape.copyFill','target':TARGET}

        self.desktop.hide_if_epoch.side_effect=hide
        self.bridge.copy_clipboard.side_effect=copy
        await self.run_action('clipboard.choice',params={'command':'shape.copyFill'})
        await self.run_action('clipboard.choice',params={'command':'shape.copyFill'})
        self.assertEqual(self.bridge.copy_clipboard.call_count,2)
        self.assertEqual(self.bridge.copy_clipboard.call_args.args[:2],
            ('s',{'command':'shape.copyFill','cache_token':token,'target':TARGET}))
        self.desktop.hide_if_epoch.assert_called_once_with(7)
        self.desktop.clipboard_feedback.assert_called_once_with(12,'已复制填充')
        self.app.dispatch.assert_not_awaited()

    async def test_cached_copy_does_not_publish_after_new_menu_takes_over(self):
        self.app._clipboard_choice={'owner':12,'epoch':7,'target':TARGET,
                                    'cache_token':'s:clipboard:3','commands':['shape.copyFill']}

        def hide(epoch):
            self.desktop.visible=False

        def copy(session, selection, before_publish):
            self.desktop.visible=True
            self.desktop.menu_epoch=8
            before_publish()
            self.fail('A stale choice must be rejected before UXP publication')

        self.desktop.hide_if_epoch.side_effect=hide
        self.bridge.copy_clipboard.side_effect=copy
        await self.run_action('clipboard.choice',params={'command':'shape.copyFill'})
        self.desktop.hide_if_epoch.assert_called_once_with(7)
        self.desktop.clipboard_feedback.assert_not_called()
        self.app.dispatch.assert_not_awaited()

    async def test_direct_paste_closes_and_updates_the_original_epoch(self):
        self.bridge.layer_context={'session':'s','document_id':1}
        async def paste(session,before_dispatch,before_publish):
            await before_dispatch(TARGET)
            before_publish()
            self.desktop.hide_if_epoch.assert_not_called()
            return {'target':TARGET,'result':json.dumps({'executed':True,'command':'pasteStyle'})}
        self.bridge.paste_clipboard.side_effect=paste
        await self.run_action('pasteStyle')
        self.desktop.hide_if_epoch.assert_called_once_with(7)
        self.desktop.clipboard_feedback.assert_called_once_with(12,'已粘贴图层样式')
        self.assertEqual(self.desktop.layer_context,self.bridge.layer_context)
        self.app.dispatch.assert_not_awaited()

    async def test_one_smart_paste_preserves_reopened_menu(self):
        self.bridge.layer_context={'session':'s','document_id':1}
        async def paste(session,before_dispatch,before_publish):
            self.assertTrue(self.app.operation_lock.locked())
            self.assertEqual(session,'s')
            await before_dispatch(TARGET)
            before_publish()
            self.desktop.menu_epoch=8
            return {'target':TARGET,'result':json.dumps({'executed':True,'command':'pasteStyle'})}
        self.bridge.paste_clipboard.side_effect=paste
        await self.run_action('pasteStyle')
        self.bridge.paste_clipboard.assert_awaited_once()
        self.bridge.transport.call.assert_not_called()
        self.desktop.clipboard_feedback.assert_not_called()
        self.desktop.hide_if_epoch.assert_not_called()
        self.assertFalse(hasattr(self.desktop,'layer_context'))

    async def test_old_uxp_still_inspects_and_dispatches_the_frozen_target(self):
        self.bridge.clipboard_protocol.return_value=((0,3,174),'s')
        self.bridge.transport.call.return_value={'clipboard_options':{'commands':['copyStyle'],'target':TARGET}}
        self.app.dispatch.return_value={'message':'完成'}
        await self.run_action()
        self.bridge.transport.call.assert_called_once_with('inspect',clipboard_options='copy')
        self.bridge.copy_clipboard.assert_not_called()
        self.app.dispatch.assert_awaited_once_with('action.execute',{'name':'copyStyle','menu_epoch':7},
            clipboard_context=(12,TARGET))

    async def test_uncertain_paste_does_not_retry_or_choose_another_path(self):
        self.bridge.paste_clipboard.side_effect=UxpResultUnknown('待核对')
        with self.assertRaises(UxpResultUnknown):await self.run_action('pasteStyle')
        self.bridge.paste_clipboard.assert_awaited_once()
        self.app.dispatch.assert_not_awaited()
        self.desktop.clipboard_chooser.assert_not_called()


class FixedPaintCopyTests(unittest.IsolatedAsyncioTestCase):
    def setUp(self):
        self.bridge=object.__new__(UxpBridge)
        self.bridge.closed=False
        self.bridge.busy=False
        self.bridge._queue_changed=asyncio.Event()
        self.bridge.execution_guard=Mock()
        self.bridge.focus_guard=Mock()
        self.bridge.clipboard_protocol=Mock(return_value=((0,3,179),'s'))
        self.bridge._execute_task=AsyncMock(side_effect=AssertionError('Read-only copy cannot create a write task'))
        self.bridge.executor=ThreadPoolExecutor(1)
        self.addCleanup(self.bridge.executor.shutdown)
        self.bridge.transport=Mock()

    async def test_fixed_shape_actions_keep_the_original_result_without_a_task(self):
        def call(operation, **kwargs):
            self.assertEqual(operation,'inspect')
            self.assertEqual(kwargs['expected_session'],'s')
            current=kwargs['clipboard_smart_copy']
            self.assertEqual(set(current),{'command','target'})
            self.assertEqual(current['target'],TARGET)
            return {'session':'s','clipboard_result':{**current,'verified':True,'count':1,
                'executed':True,'shape_clipboard_available':True,'selection_context':None}}
        self.bridge.transport.call.side_effect=call
        for action in ('shape.copyFill','shape.copyStroke','shape.copyStrokeColor','shape.copyPaint'):
            before=AsyncMock()
            result=await self.bridge.execute(action,before_dispatch=before,frozen_target=TARGET)
            before.assert_awaited_once_with({**TARGET,'instance_binding':'s'})
            self.assertEqual(result['target'],{**TARGET,'instance_binding':'s'})
            self.assertIsNone(result['task_id'])
            self.assertEqual(json.loads(result['result']),
                {'verified':True,'count':1,'shape_clipboard_available':True,'selection_context':None})
        self.assertEqual(self.bridge.transport.call.call_count,4)
        self.bridge._execute_task.assert_not_awaited()

    async def test_without_frozen_selection_guard_still_checks_verified_read_target(self):
        self.bridge.transport.call.side_effect=[
            {'target':TARGET},
            {'session':'s','clipboard_result':{'target':TARGET,'verified':True,'count':1,
             'command':'shape.copyFill','executed':True}},
        ]
        before=AsyncMock()
        await self.bridge.execute('shape.copyFill',before_dispatch=before)
        before.assert_awaited_once_with({**TARGET,'instance_binding':'s'})
        self.assertEqual([call.args[0] for call in self.bridge.transport.call.call_args_list],['capture','inspect'])
        self.bridge._execute_task.assert_not_awaited()

    async def test_replaced_session_or_multiselection_never_publishes(self):
        for invalid in ({**TARGET,'session':'other'},{**TARGET,'layer_ids':[2,3]}):
            with self.assertRaises(ValueError):
                await self.bridge.execute('shape.copyFill',frozen_target=invalid)
        self.bridge.transport.call.assert_not_called()
        self.bridge._execute_task.assert_not_awaited()


class SmartClipboardMailboxTests(unittest.TestCase):
    def setUp(self):
        self.temp=TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        root=Path(self.temp.name)
        with patch.dict(os.environ,{'APPDATA':str(root)}):
            self.transport=UxpTransport(root/'config.json')
        self.folder=self.transport.storage/'24/External/com.15100px.menu.offline-probe/PluginData'
        self.folder.mkdir(parents=True)
        (self.folder/'probe-last.json').write_text(json.dumps({'session':'s','probe_version':'0.3.179',
            'photoshop_version':'24.0.1','plugin_time_ms':time()*1000}),'utf-8')
        self.transport.config.write_text('{"token":"test-only"}','utf-8')
        self.transport.task_id='b'*32
        self.destination=self.folder/'probe-request.json'

    def call_paste(self, **kwargs):
        return self.transport.call('set_label',command=SMART_PASTE,capture_current=True,capture_session='s',**kwargs)

    def publish(self, result=None, *, response_session='s', phase='completed', **fields):
        def write(source,destination):
            request=json.loads(source.read_text('utf-8'))
            self.assertEqual(destination,self.destination)
            response={key:request[key] for key in ('id','operation')}
            response.update(schema=1,phase=phase,session=response_session,**fields)
            if request['operation']=='inspect':
                self.assertIsNone(self.transport.pending.value)
                if result is not None:response['clipboard_result']=result
                receipt=self.folder/'probe-response.json'
            else:
                durable=json.loads(self.transport.pending.path.read_bytes())
                self.assertTrue(durable['smart_paste'])
                self.assertTrue(durable['capture_current'])
                self.assertEqual(durable['id'],request['id'])
                self.assertNotIn('target',request)
                response['captured_target']=TARGET
                if result is not None:response['result']=result
                receipt=self.folder/('result-'+request['id']+'.json')
            source.replace(destination)
            receipt.write_text(json.dumps(response),'utf-8')
        return patch('backend.uxp_bridge.publish_request',side_effect=write)

    def test_copy_uses_one_nonmodifying_request_and_matches_session(self):
        result={'executed':True,'verified':True,'command':'copyStyle','count':1,'target':TARGET}
        with self.publish(result) as publish:
            reply=self.transport.call('inspect',clipboard_smart_copy={},expected_session='s')
        self.assertEqual(reply['clipboard_result'],result)
        publish.assert_called_once()
        self.assertFalse(self.transport.pending.path.exists())
        with self.publish(result,response_session='foreign'):
            with self.assertRaisesRegex(RuntimeError,'身份不符'):
                self.transport.call('inspect',clipboard_smart_copy={},expected_session='s')

    def test_smart_options_are_durable_with_a_known_no_write_result(self):
        result={'commands':['pasteStyle','shape.pasteFill'],'verified':True,'executed':False,'not_executed':True}
        with self.publish(result) as publish:
            reply=self.call_paste()
        self.assertEqual(reply['result'],result)
        publish.assert_called_once()
        restored=PendingUxp(self.transport.pending.path,self.transport.storage)
        self.assertEqual(restored.read_result()['result'],result)

    def test_expired_menu_after_durable_stage_clears_only_the_unpublished_request(self):
        def reject():
            if self.transport.pending.value:
                raise TaskCancelled('菜单已重新打开')
        with patch('backend.uxp_bridge.publish_request') as publish:
            with self.assertRaises(TaskCancelled):self.call_paste(before_publish=reject)
        publish.assert_not_called()
        self.assertFalse(self.transport.pending.path.exists())
        self.assertFalse(self.destination.exists())

    def test_malformed_or_unknown_receipt_cannot_clear_pending_or_resend(self):
        result={'verified':True,'executed':True,'command':'pasteStyle','count':2}
        with self.publish(result) as publish:
            with self.assertRaises(UxpResultUnknown):self.call_paste()
            with self.assertRaisesRegex(RuntimeError,'待核对'):self.call_paste()
        publish.assert_called_once()
        restored=PendingUxp(self.transport.pending.path,self.transport.storage)
        self.assertTrue(restored.snapshot()['active'])
        self.assertIsNone(restored.read_result())
        self.assertTrue(restored.read_result(allow_unknown=True)['result_unknown'])

    def test_only_explicitly_confirmed_pre_execution_failure_can_finish(self):
        with self.publish(phase='failed',error='粘贴已过期') as publish:
            with self.assertRaises(UxpResultUnknown):self.call_paste()
        publish.assert_called_once()
        pending=self.transport.pending
        identity=pending.value
        receipt=self.folder/('result-'+identity['id']+'.json')
        failed=json.loads(receipt.read_bytes())
        failed.update(not_executed=True,result_unknown=False)
        receipt.write_text(json.dumps(failed),'utf-8')
        self.assertEqual(pending.read_result()['error'],'粘贴已过期')
