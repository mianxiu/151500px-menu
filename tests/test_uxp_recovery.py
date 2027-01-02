import asyncio
import copy
import json
import os
from pathlib import Path
import tempfile
from threading import Event
import time
import unittest
from unittest.mock import patch

from backend.uxp_bridge import SMART_CLIPBOARD_VERSION, UxpBridge, UxpResultUnknown, publish_request
from backend.uxp_recovery import PendingUxp
from tests.test_gradient_map import BASE as MAP_BASE, REVISION as MAP_REVISION


class RecoveryTests(unittest.IsolatedAsyncioTestCase):
    async def test_array_modifier_journal_distinguishes_create_from_update(self):
        from backend.gradient_map import MODAL_EXIT
        pending=self.bridge.transport.pending
        target=dict(session='one',document_id=1,active_layer_id=2,layer_ids=[2])
        for update in (False,True):
            payload=dict(revision='one-arr-4',items=[dict(source=2)],replace_group=update,
                         params=dict(mode='linear',group_sources=True))
            request=dict(id=('a' if update else 'c')*32,session='one',operation='set_label',
                         command='layer.arrange',target=target,arrangement=payload)
            pending.begin(request,self.folder,'b'*32)
            journal=PendingUxp(pending.path,pending.storage)
            self.assertEqual(journal.value['arrangement']['managed'],'update' if update else 'create')
            proof=dict(count=1,revision='one-arr-4',group_id=2 if update else 7,
                       document_id=1,verified=True,group_sources=True)
            for change in (dict(group_id=7 if update else 2),dict(group_sources=False),
                           dict(group_id=True),dict(document_id=2)):
                self.receipt(result={**proof,**change},probe_version='0.3.366',execution_exit=MODAL_EXIT)
                self.assertIsNone(journal.read_result())
            self.receipt(result=proof,probe_version='0.3.366',execution_exit=MODAL_EXIT)
            self.assertEqual(journal.read_result()['result'],proof)
            pending.clear()

    async def test_arrangement_recovery_requires_original_revision_document_count_group_and_exit(self):
        from backend.gradient_map import MODAL_EXIT
        pulse=self.folder/'probe-last.json'
        heartbeat=json.loads(pulse.read_text('utf-8'))
        heartbeat['probe_version']='0.3.312'
        pulse.write_text(json.dumps(heartbeat),'utf-8')
        with patch('backend.uxp_bridge.publish_request') as publish:
            with self.assertRaisesRegex(RuntimeError,'0.3.313'):
                self.bridge.transport.call('inspect',arrangement_inspect=True)
            publish.assert_not_called()
        heartbeat['probe_version']='0.3.313'
        pulse.write_text(json.dumps(heartbeat),'utf-8')
        target={'session':'one','document_id':1,'active_layer_id':2,'layer_ids':[2,3]}
        payload=dict(revision='one-arr-1',items=[dict(source=2),dict(source=2)],params=dict(mode='blend'))
        with patch('backend.uxp_bridge.publish_request') as publish:
            with self.assertRaisesRegex(RuntimeError,'0.3.316'):
                self.bridge.transport.call('set_label',command='layer.arrange',target=target,
                                           arrangement=dict(payload,params=dict(mode='repeat')))
            publish.assert_not_called()
        with patch('backend.uxp_bridge.publish_request',wraps=publish_request) as publish:
            with self.assertRaises(UxpResultUnknown):
                await self.bridge.execute_arrangement(target,payload)
            journal=self.bridge.transport.pending
            self.assertEqual(journal.value['arrangement']['target'],target)
            restored=PendingUxp(journal.path,journal.storage)
            proof=dict(count=2,revision='one-arr-1',group_id=9,document_id=1,verified=True)
            self.receipt(result=proof,probe_version='0.3.313')
            self.assertIsNone(restored.read_result())
            for key,bad in [('count',1),('count',True),('revision','other'),('document_id',2),
                            ('group_id',2),('verified',False)]:
                self.receipt(result={**proof,key:bad},probe_version='0.3.313',execution_exit=MODAL_EXIT)
                self.assertIsNone(restored.read_result())
                self.assertTrue(restored.read_result(allow_unknown=True)['result_unknown'])
            self.receipt(result=proof,probe_version='0.3.313',execution_exit=MODAL_EXIT)
            self.assertEqual(restored.read_result()['result'],proof)
            await asyncio.wait_for(asyncio.shield(self.bridge._receipt_watch),2)
            publish.assert_called_once()

    async def test_automatic_receipt_check_without_status_or_replay(self):
        from backend.gradient_map import MODAL_EXIT
        from tests.test_gradient_editor import BASE
        pulse=self.folder/'probe-last.json'
        heartbeat=json.loads(pulse.read_text('utf-8'))
        heartbeat['probe_version']='0.3.261'
        pulse.write_text(json.dumps(heartbeat),'utf-8')
        target={'session':'one','document_id':1,'active_layer_id':2,'layer_ids':[2]}
        with patch('backend.uxp_bridge.publish_request',wraps=publish_request) as publish:
            with self.assertRaises(UxpResultUnknown):
                await self.bridge.execute_gradient_effect('effect-1',BASE['fill'],frozen_target=target,
                    focus_guard=lambda:None,before_dispatch=None)
            journal=self.bridge.transport.pending.value
            self.assertTrue(journal['require_effect_exit'])
            task=journal['task_id']
            receipt=dict(phase='failed',probe_version='0.3.261',execution_exit=MODAL_EXIT,result=None)
            self.receipt(**receipt,error='uncertain',result_unknown=True)
            await asyncio.sleep(.2)
            self.assertTrue(self.bridge.busy)
            self.receipt(**receipt,error='rollback verified',result_unknown=False)
            await asyncio.wait_for(asyncio.shield(self.bridge._receipt_watch),2)
            self.assertFalse(self.bridge.busy)
            self.assertFalse(self.bridge.transport.pending.path.exists())
            self.assertEqual(self.bridge.tasks.get(task)['state'],'failed')
            self.assertEqual(publish.call_count,1)

    async def test_gradient_exit_is_independent_of_verified_outcome(self):
        from backend.gradient_map import MODAL_EXIT
        pending=self.bridge.transport.pending
        target={'session':'one','document_id':1,'active_layer_id':2,'layer_ids':[2]}
        request={'id':'a'*32,'session':'one','operation':'set_label','command':'gradient.effect','target':target}
        pending.begin(request,self.folder,'b'*32,require_effect_exit=True)
        pending=PendingUxp(pending.path,pending.storage)
        proof={'verified':True,'target':target,'count':1,'placement_moves':0}
        self.receipt(probe_version='0.3.261',result=proof)
        self.assertIsNone(pending.read_result())
        for marker in [dict(MODAL_EXIT,exited=1),dict(MODAL_EXIT,schema=True),dict(MODAL_EXIT,engine='other')]:
            self.receipt(probe_version='0.3.261',execution_exit=marker,result=proof)
            self.assertIsNone(pending.read_result())
        self.receipt(probe_version='0.3.261',execution_exit=MODAL_EXIT,phase='failed',error='missing outcome')
        self.assertIsNone(pending.read_result())
        self.receipt(probe_version='0.3.261',execution_exit=MODAL_EXIT,
                     phase='failed',error='rollback uncertain',result_unknown=True)
        self.assertTrue(pending.execution_has_exited())
        self.assertIsNone(pending.read_result())
        self.receipt(probe_version='0.3.261',execution_exit=MODAL_EXIT,result=proof)
        self.assertEqual(pending.read_result()['result'],proof)
        self.receipt(probe_version='0.3.261',phase='failed',not_executed=True,result_unknown=False,
                     result=None,error='请求在执行前已过期；未修改 Photoshop')
        self.assertEqual(pending.read_result()['phase'],'failed')

    async def test_automatic_check_waits_for_worker_and_original_identity(self):
        task=await self.unknown()
        worker=asyncio.get_running_loop().create_future()
        self.bridge._operation_future=worker
        self.receipt()
        await asyncio.sleep(.2)
        self.assertTrue(self.bridge.busy)
        self.receipt(session='other')
        worker.set_result(None)
        await asyncio.sleep(.35)
        self.assertEqual(self.bridge.tasks.get(task)['state'],'result-unknown')
        self.assertTrue(self.bridge.busy)
        self.receipt()
        await asyncio.wait_for(asyncio.shield(self.bridge._receipt_watch),2)
        self.assertFalse(self.bridge.busy)
        self.assertEqual(self.bridge.tasks.get(task)['state'],'succeeded')

    async def test_gradient_map_reconciles_only_the_exact_task_and_native_history(self):
        from backend.gradient_map import MODAL_EXIT

        pulse = self.folder/'probe-last.json'
        heartbeat = json.loads(pulse.read_text('utf-8'))
        heartbeat.update(probe_version='0.3.199', gradient_map_commit_available=True)
        pulse.write_text(json.dumps(heartbeat), 'utf-8')
        target = {'session':'one','document_id':1,'active_layer_id':2,'layer_ids':[2]}
        changed = copy.deepcopy(MAP_BASE)
        changed['stops'][0]['rgb'][0] = 220
        request = {'revision':MAP_REVISION,'history_id':83,'baseline':MAP_BASE,'gradient':changed}

        async def before_dispatch(actual):
            self.assertEqual(actual['document_id'],target['document_id'])

        def bind(frozen, *, focus_guard):
            self.assertEqual(frozen,target)
            focus_guard()
            self.bridge._captured_app=target['session']
            self.bridge._captured_target=dict(target)
            return {**target,'instance_binding':target['session']}

        with patch.dict(os.environ, {'PX_MENU_GRADIENT_MAP_TRIAL':'1'}), \
                patch.object(self.bridge, '_bind_menu_target', side_effect=bind), \
                patch('backend.uxp_bridge.publish_request', wraps=publish_request) as publish:
            with self.assertRaises(UxpResultUnknown):
                await self.bridge.execute_gradient_map(request,frozen_target=target,
                    focus_guard=lambda: None,before_dispatch=before_dispatch)
            pending = self.bridge.transport.pending
            rebound = PendingUxp(pending.path, pending.storage)
            self.assertEqual(rebound.value['gradient_map_edit'],{**request,'target':target})
            self.assertEqual(rebound.value['task_record']['action'],'gradient.map')
            original = (self.folder/'probe-request.json').read_bytes()
            proof = {'verified':True,'target':target,'revision':MAP_REVISION,'gradient':changed,
                     'before_history':83,'after_history':86,'previous_history':83,'before_count':4,'after_count':5}
            self.receipt(result={**proof,'after_count':6}, execution_exit=MODAL_EXIT)
            self.assertTrue((await self.bridge.reconcile_result())['active'])
            self.assertEqual(pending.value,rebound.value)
            self.receipt(result=proof, execution_exit=MODAL_EXIT)
            self.assertFalse((await self.bridge.reconcile_result())['active'])
            self.assertEqual(publish.call_count,1)
            self.assertEqual(original,(self.folder/'probe-request.json').read_bytes())

    async def test_frame_exit_requires_original_modal_receipt(self):
        pending=self.bridge.transport.pending
        pending.begin({'id':'a'*32,'session':'one','operation':'set_label','command':'layer.frame'},self.folder,'b'*32)
        self.assertFalse(pending.execution_has_exited())
        self.receipt(probe_version='0.3.98',execution_exit={'schema':1,'engine':'uxp-modal','exited':True},result_unknown=True)
        self.assertTrue(pending.execution_has_exited())
        self.assertIsNotNone(pending.value)
        self.assertIsNone(pending.read_result())
        pending.clear()

    async def test_thumbnail_receipt_limit_is_bounded_and_does_not_expand_other_commands(self):
        pending=self.bridge.transport.pending
        request={'id':'a'*32,'session':'one','operation':'set_label','command':'layer.thumbnail'}
        pending.begin(request,self.folder,'b'*32)
        self.receipt(result={'available':True,'width':128,'height':128,'pixels':[255]*65536})
        self.assertTrue(pending.read_result()['result']['available'])
        restored=PendingUxp(pending.path,pending.storage);self.assertIs(restored.value['thumbnail'],True)
        self.receipt(result={'pixels':[255]*150000});self.assertIsNone(pending.read_result())
        pending.clear()
        pending.begin({**request,'command':'label'},self.folder,'c'*32)
        self.receipt(result={'pixels':[255]*65536});self.assertIsNone(pending.read_result())
        with self.assertRaises(ValueError):pending.validate({**pending.value,'thumbnail':False})
        pending.clear()

    async def test_direct_caps_late_receipt_requires_bound_target_before_releasing_busy(self):
        self.heartbeat()
        heartbeat=json.loads((self.folder/'probe-last.json').read_text('utf-8'));heartbeat['probe_version']='0.3.34'
        (self.folder/'probe-last.json').write_text(json.dumps(heartbeat),'utf-8')
        with patch('backend.uxp_bridge.publish_request',wraps=publish_request) as publish:
            with self.assertRaises(UxpResultUnknown):await self.bridge.execute('selectAbove',capture_current=True)
            task=self.bridge.tasks.snapshot()['items'][0]['id'];original=(self.folder/'probe-request.json').read_bytes()
            self.assertTrue(self.bridge.transport.pending.value['capture_current'])
            self.receipt()
            self.assertTrue((await self.bridge.reconcile_result())['active'])
            self.assertEqual(self.bridge.tasks.get(task)['state'],'result-unknown')
            for target in ({'session':'other','document_id':1,'active_layer_id':2,'layer_ids':[2]},
                           {'session':'one','document_id':1,'active_layer_id':2,'layer_ids':[3]}):
                self.receipt(captured_target=target);self.assertTrue((await self.bridge.reconcile_result())['active'])
            self.receipt(captured_target={'session':'one','document_id':1,'active_layer_id':2,'layer_ids':[2]})
            self.assertFalse((await self.bridge.reconcile_result())['active'])
            self.assertEqual(self.bridge.tasks.get(task)['target']['layer_ids'],[2])
            self.assertEqual(self.bridge.tasks.get(task)['state'],'succeeded')
            self.assertEqual(publish.call_count,1);self.assertEqual(original,(self.folder/'probe-request.json').read_bytes())

    async def asyncSetUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)
        self.env = patch.dict(os.environ, {'APPDATA':str(self.root)})
        self.env.start()
        self.folder = self.root/'Adobe/UXP/PluginsStorage/PHSP/24/External/com.15100px.menu.offline-probe/PluginData'
        self.folder.mkdir(parents=True)
        self.heartbeat()
        self.config = self.root/'config.json'
        self.config.write_text(json.dumps({'token':'private-token'}))
        self.bridge = self.make_bridge()

    def make_bridge(self):
        bridge = UxpBridge(self.root/'tasks.json', self.config)
        bridge.operation_timeout = 1
        bridge.transport.response_timeout = .025
        def capture():
            bridge._captured_target={'session':'one','document_id':1,'active_layer_id':2,'layer_ids':[2]}
            return dict(bridge._captured_target)
        bridge._capture_target = capture
        return bridge

    def heartbeat(self, session='one', age=0):
        (self.folder/'probe-last.json').write_text(json.dumps({'probe_version':'0.3.8','session':session,'photoshop_version':'24.0.1','plugin_time_ms':time.time()*1000-age}))

    async def asyncTearDown(self):
        await self.bridge.close()
        self.env.stop()
        self.temp.cleanup()

    async def unknown(self):
        with self.assertRaises(UxpResultUnknown):await self.bridge.execute('label.red')
        await asyncio.sleep(0)
        self.assertTrue(self.bridge.busy)
        return self.bridge.tasks.snapshot()['items'][0]['id']

    async def test_shortcut_group_toggle_requires_new_plugin_and_keeps_source_receipt(self):
        heartbeat=self.folder/'probe-last.json'
        meta=json.loads(heartbeat.read_text('utf-8'))
        heartbeat.write_text(json.dumps(dict(meta,probe_version='0.3.287')))
        with patch('backend.uxp_bridge.publish_request') as publish:
            with self.assertRaisesRegex(RuntimeError,'0.3.288'):
                await self.bridge.execute('collapseGroups',capture_current=True)
            publish.assert_not_called()
        heartbeat.write_text(json.dumps(dict(meta,probe_version='0.3.288')))
        target=dict(session='one',document_id=1,layer_ids=[2],active_layer_id=2)
        def complete(temporary,destination):
            publish_request(temporary,destination)
            self.receipt(captured_target=target,result=dict(command='collapseGroups',verified=True,
                count=1,group_ids=[5],expanded=False,selected_groups=True))
        with patch('backend.uxp_bridge.publish_request',side_effect=complete) as publish:
            done=await self.bridge.execute('collapseGroups',capture_current=True)
            self.assertIn('折叠并选中',done['message'])
            self.assertEqual(done['target']['layer_ids'],[2])
            self.assertFalse((await self.bridge.reconcile_result())['active'])
            self.assertEqual(publish.call_count,1)
        self.assertEqual(self.bridge._result_message('collapseGroups','{"expanded":true,"count":2}'),'已展开 2 个图层组')
        self.assertEqual(self.bridge._result_message('collapseGroups','{"expanded":true,"count":2,"restored_layers":4}'),
                         '已展开 2 个图层组，恢复选中 4 个图层')

    async def test_menu_collapse_preserves_group_identity_after_success(self):
        heartbeat=self.folder/'probe-last.json'
        meta=json.loads(heartbeat.read_text('utf-8'))
        heartbeat.write_text(json.dumps(dict(meta,probe_version='0.3.286')))
        target=dict(session='one',document_id=1,layer_ids=[2],active_layer_id=2,collapse_group_ids=[5])
        def complete(temporary,destination):
            publish_request(temporary,destination)
            self.receipt(result=dict(command='collapseGroups',verified=True,count=1,group_ids=[5]))
        with patch('backend.uxp_bridge.publish_request',side_effect=complete) as publish:
            await self.bridge.execute('collapseGroups',frozen_target=target)
            self.assertFalse((await self.bridge.reconcile_result())['active'])
            self.assertFalse(self.bridge.busy)
            self.assertFalse(self.bridge.transport.pending.path.exists())
            self.assertEqual(publish.call_count,1)
        self.assertEqual(self.bridge.tasks.snapshot()['items'][0]['target']['collapse_group_ids'],[5])

    async def test_empty_creation_journal_requires_matching_command_and_document(self):
        target={'session':'one','document_id':12,'active_layer_id':None,'layer_ids':[]}
        heartbeat=self.folder/'probe-last.json'
        meta=json.loads(heartbeat.read_text('utf-8'))
        heartbeat.write_text(json.dumps(dict(meta,probe_version='0.3.264')))
        with self.assertRaisesRegex(RuntimeError,'0.3.265'):
            await self.bridge.execute('layer.new',frozen_target=target)
        self.assertFalse(self.bridge.transport.pending.path.exists())
        heartbeat.write_text(json.dumps(dict(meta,probe_version='0.3.265')))
        with self.assertRaises(UxpResultUnknown):
            await self.bridge.execute('layer.new',frozen_target=target)
        journal=self.bridge.transport.pending
        value=json.loads(journal.path.read_text('utf-8'))
        record=value['task_record']
        self.assertEqual(record['target'],dict(target,instance_binding='one'))
        journal.validate(value)
        for key,item in [('document_id',0),('active_layer_id',2),('session','two')]:
            invalid=dict(record,target=dict(record['target'],**{key:item}))
            with self.assertRaises(ValueError):journal.validate(dict(value,task_record=invalid))
        with self.assertRaises(ValueError):journal.validate(dict(value,task_record=dict(record,action='layer.group')))
        self.assertTrue(self.bridge.busy)

    async def test_empty_canvas_pen_journal_requires_matching_tool_and_document(self):
        target={'session':'one','document_id':12,'active_layer_id':None,'layer_ids':[]}
        heartbeat=self.folder/'probe-last.json'
        meta=json.loads(heartbeat.read_text('utf-8'))
        heartbeat.write_text(json.dumps(dict(meta,probe_version='0.3.262')))
        with self.assertRaisesRegex(RuntimeError,'0.3.263'):
            await self.bridge.execute('tool.pen',frozen_target=target,inspect_tool=True)
        self.assertFalse(self.bridge.transport.pending.path.exists())
        heartbeat.write_text(json.dumps(dict(meta,probe_version='0.3.263')))
        with self.assertRaises(UxpResultUnknown):
            await self.bridge.execute('tool.pen',frozen_target=target,inspect_tool=True)
        journal=self.bridge.transport.pending
        value=json.loads(journal.path.read_text('utf-8'))
        record=value['task_record']
        self.assertEqual(record['target'],dict(target,instance_binding='one'))
        journal.validate(value)
        for key,item in [('document_id',0),('active_layer_id',2),('session','two')]:
            invalid=dict(record,target=dict(record['target'],**{key:item}))
            with self.assertRaises(ValueError):journal.validate(dict(value,task_record=invalid))
        with self.assertRaises(ValueError):journal.validate(dict(value,task_record=dict(record,action='label.red')))
        self.assertTrue(self.bridge.busy)

    async def test_rebuilds_original_task_after_a_crash_before_ui_history_write(self):
        store=self.bridge.tasks
        store.write_delay=store.max_write_delay=10
        with patch.object(store,'flush',wraps=store.flush) as flush:
            task=await self.unknown()
            flush.assert_not_called()
        journal=self.bridge.transport.pending
        self.assertFalse(store.path.exists(),'Mutation publication does not wait for the UI history')
        pending=journal.value
        original=self.bridge.tasks.get(task)
        record=pending['task_record']
        for field in ('id','action','label','channel','created_at','target'):
            self.assertEqual(record[field],original[field])
        self.assertEqual(json.loads(journal.path.read_text('utf-8')),pending)
        self.assertNotIn('private-token',journal.path.read_text('utf-8'))
        request_path=self.folder/'probe-request.json'
        original_request=request_path.read_bytes()
        await self.bridge.close()
        store.path.unlink()  # Simulate a crash that lost the deferred UI file.
        self.bridge=self.make_bridge()
        restored=self.bridge.tasks.get(task)
        self.assertTrue(restored['restored']);self.assertEqual(restored['state'],'result-unknown')
        self.assertEqual(restored['target'],original['target'])
        self.assertEqual(restored['created_at'],original['created_at'])
        self.assertTrue(self.bridge.can_resume_reconciliation())
        with patch.object(self.bridge.transport,'call',side_effect=AssertionError('Recovery cannot submit a request')):
            for changes in ({'phase':'accepted'},{'id':'e'*32},{'session':'other'},{'result_unknown':True}):
                self.receipt(**changes)
                self.assertTrue((await self.bridge.reconcile_result())['active'])
                self.assertEqual(self.bridge.tasks.get(task)['state'],'result-unknown')
            self.receipt()
            self.assertFalse((await self.bridge.reconcile_result())['active'])
        self.assertFalse(journal.path.exists())
        self.assertEqual(request_path.read_bytes(),original_request)
        self.assertEqual(self.bridge.tasks.get(task)['state'],'succeeded')
        self.assertEqual(json.loads(store.path.read_text('utf-8'))['items'][0]['id'],task)

    async def test_completed_history_does_not_remove_an_absent_or_conflicting_receipt(self):
        task=await self.unknown()
        pending=self.bridge.transport.pending
        self.bridge.tasks.update(task,'succeeded')
        original=pending.path.read_bytes()
        self.assertTrue((await self.bridge.reconcile_result())['active'])
        self.receipt(phase='failed',error='operation failed')
        self.assertTrue((await self.bridge.reconcile_result())['active'])
        self.assertEqual(pending.path.read_bytes(),original)
        self.assertTrue(self.bridge.busy)
        self.receipt()
        self.assertFalse((await self.bridge.reconcile_result())['active'])
        self.assertFalse(pending.path.exists())

    async def test_history_write_error_detected_after_journal_prevents_dispatch(self):
        store=self.bridge.tasks
        journal=self.bridge.transport.pending
        original=journal.begin
        def save(*args,**kwargs):
            original(*args,**kwargs)
            self.assertTrue(journal.path.exists())
            store.persistence_error='任务记录保存失败：disk full'
        try:
            with patch.object(journal,'begin',side_effect=save),patch('backend.uxp_bridge.publish_request') as publish:
                with self.assertRaisesRegex(RuntimeError,'保存失败'):await self.bridge.execute('label.red')
                publish.assert_not_called()
            self.assertFalse((self.folder/'probe-request.json').exists())
            self.assertFalse(journal.path.exists(),'No request was dispatched')
        finally:
            store.persistence_error=''

    async def test_invalid_journal_task_identity_preserves_original_pending(self):
        await self.unknown()
        pending=self.bridge.transport.pending
        original=pending.path.read_text('utf-8')
        for changes in ({'id':'d'*32},{'channel':'com-jsx'},{'target':{'session':'other'}},
                        {'action':'document.recent'},{'timeline':[{}]}):
            with self.subTest(changes=changes):
                value=json.loads(original);value['task_record'].update(changes)
                pending.path.write_text(json.dumps(value),'utf-8')
                restored=PendingUxp(pending.path,pending.storage)
                self.assertIsNone(restored.value);self.assertTrue(restored.snapshot()['active'])
                self.assertIn('损坏',restored.error)
        pending.path.write_text(original,'utf-8')

    async def test_pending_session_freshness_is_metadata_only_and_never_clears_unknown(self):
        await self.unknown()
        pending=self.bridge.transport.pending;original=pending.path.read_bytes()
        for session,age,expected in [('one',0,True),('other',0,False),('one',16000,False)]:
            self.heartbeat(session,age)
            self.assertIs(pending.snapshot()['session_current'],expected)
            self.assertEqual(pending.path.read_bytes(),original)
            self.assertTrue(self.bridge.busy)
        (self.folder/'probe-last.json').write_text('{')
        self.assertFalse(pending.snapshot()['session_current'])

    async def test_restart_requires_durable_unknown_and_no_live_worker(self):
        await self.unknown()
        pending = self.bridge.transport.pending
        original = pending.path.read_bytes()
        self.assertTrue(self.bridge.can_resume_reconciliation())
        self.bridge._uxp_worker_active = True
        self.assertFalse(self.bridge.can_resume_reconciliation())
        self.bridge._uxp_worker_active = False
        worker = asyncio.get_running_loop().create_future()
        self.bridge._operation_future = worker
        self.assertFalse(self.bridge.can_resume_reconciliation())
        worker.set_result(None)
        self.assertTrue(self.bridge.can_resume_reconciliation())
        self.assertEqual(pending.path.read_bytes(), original)
        pending.path.write_bytes(b'{}')
        self.assertFalse(self.bridge.can_resume_reconciliation())

    async def test_recovery_waits_for_worker_and_never_clears_replaced_journal(self):
        await self.unknown()
        pending=self.bridge.transport.pending
        self.receipt()
        future=self.bridge.transport.native_future=asyncio.get_running_loop().create_future()
        self.assertEqual((await self.bridge.reconcile_result())['phase'],'running')
        self.assertTrue(self.bridge.has_active_operation())
        self.assertFalse(self.bridge.can_resume_reconciliation())
        future.set_result(None)
        pending.path.write_bytes(b'{}')
        self.assertEqual((await self.bridge.reconcile_result())['phase'],'identity-changed')
        with self.assertRaises(RuntimeError):pending.clear()
        self.assertEqual(pending.path.read_bytes(),b'{}')
        self.assertTrue(self.bridge.busy)

    async def test_full_restart_reconciles_late_receipt_before_releasing_com(self):
        from backend.main import Application
        task = await self.unknown()
        app = Application(15151, runtime=self.root, bridge=self.bridge)
        self.receipt()
        with patch.object(self.bridge.transport, 'call', side_effect=AssertionError('replayed')):
            await app.dispatch('service.restart', {})
        self.assertEqual(self.bridge.tasks.get(task)['state'], 'succeeded')
        self.assertFalse(self.bridge.transport.pending.path.exists())
        self.assertFalse(self.bridge.busy)
        self.assertTrue(app.closing and app.restart_requested and app.restart_via_desktop)
        with self.assertRaises(RuntimeError):
            await app.dispatch('service.restart', {})

    async def test_full_restart_preserves_unknown_and_rejects_running_worker(self):
        from backend.main import Application
        task = await self.unknown()
        app = Application(15151, runtime=self.root, bridge=self.bridge)
        pending = self.bridge.transport.pending
        original = pending.path.read_bytes()
        worker = asyncio.get_running_loop().create_future()
        self.bridge._operation_future = worker
        with self.assertRaises(RuntimeError):
            await app.dispatch('service.restart', {})
        self.assertFalse(app.closing or app.restart_requested)
        self.assertFalse(worker.cancelled())
        worker.set_result(None)
        result = await app.dispatch('service.restart.desktop', {})
        self.assertIn('继续核对', result['message'])
        self.assertEqual(pending.path.read_bytes(), original)
        self.assertEqual(self.bridge.tasks.get(task)['state'], 'result-unknown')
        self.assertTrue(self.bridge.busy and app.restart_via_desktop)

    async def test_restart_saves_failed_gradient_but_never_interrupts_preview(self):
        from backend.main import Application
        from types import SimpleNamespace
        from unittest.mock import AsyncMock
        app = Application(15151, runtime=self.root, bridge=self.bridge)
        editor = app.gradient_editor = SimpleNamespace(hwnd=1, phase='error', preview=object(),
                                                        task=None, flush_draft=AsyncMock())
        with self.assertRaises(RuntimeError):
            await app.dispatch('service.restart', {})
        editor.preview = None
        editor.flush_draft.side_effect = OSError('draft')
        with self.assertRaises(OSError):
            await app.dispatch('service.restart', {})
        self.assertFalse(app.restart_requested or app.closing or app.restart_preparing)
        editor.flush_draft.side_effect = None
        await app.dispatch('service.restart', {})
        self.assertEqual(editor.flush_draft.await_count, 2)
        self.assertTrue(app.restart_requested)

    def receipt(self, **changes):
        pending = self.bridge.transport.pending.value
        data = {key:pending[key] for key in ('id','session','operation')}
        data.update(schema=1,phase='completed',result={'count':1,'verified':True})
        data.update(changes)
        (self.folder/('result-'+pending['id']+'.json')).write_text(json.dumps(data))

    def clipboard_response(self, temporary, destination, *, chooser=False):
        publish_request(temporary,destination)
        request=json.loads(destination.read_text('utf-8'))
        if request['command']=='clipboard.smartPaste':
            result={'verified':True,'executed':False,'not_executed':True,'commands':['pasteStyle','shape.pastePaint']} if chooser else {
                'verified':True,'executed':True,'command':'shape.pasteFill','count':1}
            self.receipt(result=result,captured_target={'session':'one','document_id':1,'active_layer_id':2,'layer_ids':[2]})
        else:self.receipt()

    async def smart_paste(self):
        heartbeat=self.folder/'probe-last.json'
        ready=json.loads(heartbeat.read_text('utf-8'))
        ready['probe_version']='.'.join(map(str,SMART_CLIPBOARD_VERSION))
        heartbeat.write_text(json.dumps(ready),'utf-8')
        return await self.bridge.paste_clipboard('one',None,lambda:None)

    async def test_verified_paste_can_return_before_history_but_next_write_waits(self):
        store=self.bridge.tasks
        flush=store.flush
        waiting,release=asyncio.Event(),asyncio.Event()
        async def slow_flush():
            waiting.set();await release.wait();await flush()
        next_write=None
        with patch.object(store,'flush',side_effect=slow_flush),patch('backend.uxp_bridge.publish_request',side_effect=self.clipboard_response) as publish:
            try:
                returned=await asyncio.wait_for(self.smart_paste(),2)
                self.assertTrue(json.loads(returned['result'])['executed'])
                await asyncio.wait_for(waiting.wait(),2)
                self.assertTrue(self.bridge.busy)
                self.assertTrue(self.bridge.transport.pending.path.exists())
                next_write=asyncio.create_task(self.bridge.execute('label.red'))
                await asyncio.sleep(0)
                self.assertFalse(next_write.done());publish.assert_called_once()
            finally:
                release.set()
                if next_write:await next_write
        self.assertEqual(publish.call_count,2)
        self.assertFalse(self.bridge.busy)
        self.assertFalse(self.bridge.transport.pending.path.exists())

    async def test_clipboard_chooser_still_waits_for_durable_history(self):
        store=self.bridge.tasks
        flush=store.flush
        waiting,release=asyncio.Event(),asyncio.Event()
        async def slow_flush():
            waiting.set();await release.wait();await flush()
        with patch.object(store,'flush',side_effect=slow_flush),patch('backend.uxp_bridge.publish_request',
                side_effect=lambda a,b:self.clipboard_response(a,b,chooser=True)):
            chooser=asyncio.create_task(self.smart_paste())
            try:
                await asyncio.wait_for(waiting.wait(),2)
                self.assertFalse(chooser.done())
                self.assertTrue(self.bridge.transport.pending.path.exists())
            finally:release.set()
            self.assertFalse(json.loads((await chooser)['result'])['executed'])
        self.assertFalse(self.bridge.transport.pending.path.exists())

    async def test_closing_waits_for_deferred_terminal_history(self):
        store=self.bridge.tasks
        flush=store.flush
        waiting,release=asyncio.Event(),asyncio.Event()
        async def slow_flush():
            waiting.set();await release.wait();await flush()
        with patch.object(store,'flush',side_effect=slow_flush),patch('backend.uxp_bridge.publish_request',side_effect=self.clipboard_response):
            await asyncio.wait_for(self.smart_paste(),2)
            await asyncio.wait_for(waiting.wait(),2)
            closing=asyncio.create_task(self.bridge.close())
            try:
                await asyncio.sleep(0)
                self.assertFalse(closing.done())
                self.assertTrue(self.bridge.closed)
                self.assertTrue(self.bridge.transport.pending.path.exists())
            finally:release.set()
            await closing
        self.assertEqual(json.loads(store.path.read_text('utf-8'))['items'][0]['state'],'succeeded')
        self.bridge=self.make_bridge()
        self.assertFalse(self.bridge.busy)
        self.assertFalse(self.bridge.transport.pending.path.exists())

    async def test_verified_paste_keeps_original_journal_when_deferred_history_fails(self):
        store=self.bridge.tasks
        with patch.object(store,'flush',side_effect=RuntimeError('disk full')),patch('backend.uxp_bridge.publish_request',side_effect=self.clipboard_response) as publish:
            with self.assertLogs(level='ERROR'):
                returned=await asyncio.wait_for(self.smart_paste(),2)
                async_reconcile=self.bridge._terminal_reconcile
                if async_reconcile:await async_reconcile
            self.assertTrue(json.loads(returned['result'])['executed'])
            self.assertTrue(self.bridge.busy)
            pending=self.bridge.transport.pending
            self.assertTrue(pending.path.exists());self.assertEqual(pending.read_result()['phase'],'completed')
            with self.assertRaisesRegex(RuntimeError,'disk full'):await self.bridge.execute('label.red')
            publish.assert_called_once()
        self.assertFalse((await self.bridge.reconcile_result())['active'])

    async def test_late_success_updates_same_task_without_republication(self):
        with patch('backend.uxp_bridge.publish_request',wraps=publish_request) as publish:
            task = await self.unknown()
            original = (self.folder/'probe-request.json').read_bytes()
            for _ in range(3):
                self.assertTrue((await self.bridge.reconcile_result())['active'])
            with self.assertRaises(RuntimeError):await self.bridge.execute('label.blue')
            self.receipt()
            result = await self.bridge.reconcile_result()
            self.assertFalse(result['active']);self.assertFalse(self.bridge.busy)
            self.assertEqual(self.bridge.tasks.get(task)['state'],'succeeded')
            self.assertTrue(self.bridge.tasks.get(task)['reconciled'])
            self.assertEqual(len(self.bridge.tasks.records),1)
            self.assertEqual(publish.call_count,1)
            self.assertEqual((self.folder/'probe-request.json').read_bytes(),original)
            self.assertFalse(self.bridge.transport.pending.path.exists())

    async def test_restart_then_final_failure_is_confirmed_without_execution(self):
        task = await self.unknown()
        self.receipt(phase='failed',error='target changed')
        await self.bridge.close()
        self.bridge = self.make_bridge()
        self.assertTrue(self.bridge.busy)
        self.assertTrue(self.bridge.tasks.get(task)['restored'])
        with patch.object(self.bridge.transport,'call',side_effect=AssertionError('No request during recovery')):
            await self.bridge.reconcile_result()
        self.assertFalse(self.bridge.busy)
        self.assertEqual(self.bridge.tasks.get(task)['state'],'failed')
        self.assertEqual(self.bridge.tasks.get(task)['error'],'target changed')
        self.assertTrue(self.bridge.tasks.get(task)['restored'])
        with self.assertRaises(ValueError):self.bridge.tasks.update(task,'running')

    async def test_session_change_and_stale_heartbeat_do_not_clear_unknown(self):
        task = await self.unknown()
        self.heartbeat('two')
        self.assertIn('会话已改变',self.bridge._status_snapshot()['uxp_recovery']['message'])
        await self.bridge.reconcile_result();self.assertTrue(self.bridge.busy)
        self.heartbeat(age=30000)
        self.assertIn('通讯中断',self.bridge._status_snapshot()['uxp_recovery']['message'])
        self.receipt(session='two')
        await self.bridge.reconcile_result()
        self.assertEqual(self.bridge.tasks.get(task)['state'],'result-unknown')
        # Original final receipt remains authoritative after the host restarts.
        self.receipt()
        await self.bridge.reconcile_result();self.assertFalse(self.bridge.busy)

    async def test_accepted_corrupt_wrong_id_and_unknown_failure_are_not_terminal_proof(self):
        task = await self.unknown()
        for changes in ({'phase':'accepted'},{'id':'f'*32},{'operation':'new_document'},
                        {'phase':'failed','error':'rollback uncertain','result_unknown':True}):
            self.receipt(**changes)
            await self.bridge.reconcile_result();self.assertTrue(self.bridge.busy)
        p=self.bridge.transport.pending.value
        (self.folder/('result-'+p['id']+'.json')).write_text('{')
        await self.bridge.reconcile_result();self.assertTrue(self.bridge.busy)
        (self.folder/('result-'+p['id']+'.json')).write_text('[]')
        await self.bridge.reconcile_result();self.assertTrue(self.bridge.busy)
        self.assertEqual(self.bridge.tasks.get(task)['state'],'result-unknown')

    async def test_legacy_rollback_failure_without_native_flag_remains_unknown(self):
        task=await self.unknown()
        for text in ('预览回滚结果待核对','Error: 预览回滚结果待核对'):
            self.receipt(phase='failed',error=text,result_unknown=False)
            pending=self.bridge.transport.pending
            original=(self.folder/('result-'+pending.value['id']+'.json')).read_bytes()
            self.assertIsNone(pending.read_result())
            self.assertTrue(pending.read_result(allow_unknown=True)['result_unknown'])
            self.assertTrue((await self.bridge.reconcile_result())['active'])
            self.assertTrue(self.bridge.busy)
            self.assertEqual(self.bridge.tasks.get(task)['state'],'result-unknown')
            self.assertEqual((self.folder/('result-'+pending.value['id']+'.json')).read_bytes(),original)

    async def test_misclassified_failed_history_cannot_clear_unknown_rollback_receipt(self):
        task=await self.unknown()
        self.receipt(phase='failed',error='Error: 预览回滚结果待核对',result_unknown=False)
        self.bridge.tasks.update(task,'failed',error='Error: 预览回滚结果待核对')
        self.assertTrue((await self.bridge.reconcile_result())['active'])
        self.assertTrue(self.bridge.busy)
        self.assertTrue(self.bridge.transport.pending.path.exists())

    async def test_other_known_failure_still_reconciles_normally(self):
        task=await self.unknown()
        self.receipt(phase='failed',error='Error: unsupported setter',result_unknown=False)
        await self.bridge.reconcile_result()
        self.assertFalse(self.bridge.busy)
        self.assertEqual(self.bridge.tasks.get(task)['state'],'failed')

    async def test_pending_contains_no_token_and_bad_journal_blocks_after_restart(self):
        await self.unknown()
        text=self.bridge.transport.pending.path.read_text()
        self.assertNotIn('private-token',text);self.assertNotIn('token',text)
        await self.bridge.close()
        self.bridge.transport.pending.path.write_text('broken')
        self.bridge=self.make_bridge()
        self.assertTrue(self.bridge.busy)
        self.assertEqual(self.bridge._status_snapshot()['uxp_recovery']['state'],'invalid')
        with self.assertRaises(RuntimeError):await self.bridge.execute('label.blue')

    async def test_failed_journal_write_prevents_request_publication(self):
        with patch.object(self.bridge.transport.pending,'begin',side_effect=OSError('disk full')):
            with self.assertRaises(RuntimeError):await self.bridge.execute('label.red')
        self.assertFalse((self.folder/'probe-request.json').exists())
        self.assertFalse(self.bridge.busy)

    async def test_live_worker_keeps_ownership_until_it_finishes(self):
        self.bridge.operation_timeout=5
        self.bridge.transport.response_timeout=5
        loop=asyncio.get_running_loop()
        published=asyncio.Event()
        release=Event()
        wait_for=asyncio.wait_for

        def hold_published_request(temporary,destination):
            publish_request(temporary,destination)
            loop.call_soon_threadsafe(published.set)
            if not release.wait(5):raise RuntimeError('Test did not release the UXP worker')

        async def time_out_after_publication(waiting,timeout):
            if getattr(self.bridge,'_operation_future',None) is None:
                return await wait_for(waiting,timeout)
            await wait_for(published.wait(),timeout)
            # Simulate the caller's timeout after the durable publish, with the
            # worker held behind the shield until we have checked its ownership.
            waiting.cancel()
            raise asyncio.TimeoutError

        with patch('backend.uxp_bridge.publish_request',side_effect=hold_published_request) as publish:
            try:
                with patch('backend.photoshop_bridge.asyncio.wait_for',side_effect=time_out_after_publication):
                    with self.assertRaisesRegex(RuntimeError,'操作超时'):
                        await self.bridge.execute('label.red')
                worker=self.bridge._operation_future
                self.assertFalse(worker.done())
                request_path=self.folder/'probe-request.json'
                original=request_path.read_bytes()
                self.receipt()
                self.assertTrue((await self.bridge.reconcile_result())['active'])
                self.assertTrue(self.bridge.busy)
                self.assertFalse(worker.done())
            finally:
                release.set()
            await wait_for(asyncio.shield(worker),5)
            self.assertFalse((await self.bridge.reconcile_result())['active'])
            publish.assert_called_once()
            self.assertEqual(request_path.read_bytes(),original)
        self.assertFalse(self.bridge.busy)
        self.assertEqual(self.bridge.tasks.snapshot()['items'][0]['state'],'succeeded')

    async def test_restored_missing_history_never_unblocks(self):
        await self.unknown()
        self.receipt()
        self.bridge.tasks.records.clear()
        result=await self.bridge.reconcile_result()
        self.assertIn('历史记录缺失',result['message']);self.assertTrue(self.bridge.busy)

    async def test_terminal_history_is_flushed_before_removing_pending(self):
        task=await self.unknown();self.receipt()
        flush=self.bridge.tasks.flush
        async def blocked():raise RuntimeError('history disk full')
        self.bridge.tasks.flush=blocked
        with self.assertRaises(RuntimeError):await self.bridge.reconcile_result()
        self.assertTrue(self.bridge.transport.pending.path.exists());self.assertTrue(self.bridge.busy)
        self.bridge.tasks.flush=flush
        await self.bridge.reconcile_result()
        self.assertFalse(self.bridge.busy)
        self.assertEqual(self.bridge.tasks.get(task)['state'],'succeeded')

    async def test_pending_path_outside_plugin_storage_is_rejected(self):
        await self.unknown()
        value=dict(self.bridge.transport.pending.value,folder=str(self.root/'elsewhere/PluginData'))
        self.bridge.transport.pending.path.write_text(json.dumps(value))
        restored=PendingUxp(self.bridge.transport.pending.path,self.bridge.transport.storage)
        self.assertTrue(restored.error);self.assertIsNone(restored.value)
