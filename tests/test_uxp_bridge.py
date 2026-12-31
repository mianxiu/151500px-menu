import asyncio,json,tempfile,unittest,time
from pathlib import Path
from unittest.mock import Mock,patch
from backend.uxp_bridge import UxpBridge,UxpResultUnknown,UxpTransport,publish_request,read_heartbeat

class UxpStatusIsolationTests(unittest.TestCase):
    def test_menu_read_cancel_does_not_touch_original_operation_or_new_menu(self):
        from types import SimpleNamespace
        with tempfile.TemporaryDirectory() as base:
            root=Path(base);bridge=object.__new__(UxpBridge)
            config=root/'config.json';config.write_text('{"token":"test"}','utf-8')
            bridge.transport=SimpleNamespace(config=config)
            original=b'{"id":"operation-result-unknown"}'
            (root/'uxp-pending.json').write_bytes(original)
            (root/'menu-context-request.json').write_text('{"id":"new-menu"}','utf-8')
            bridge.cancel_menu_context({'id':'old-menu','session':'s','folder':root})
            self.assertEqual(json.loads((root/'menu-context-cancel.json').read_text()),{'id':'old-menu','session':'s','token':'test'})
            self.assertEqual((root/'uxp-pending.json').read_bytes(),original)
            self.assertEqual(json.loads((root/'menu-context-request.json').read_text())['id'],'new-menu')
            self.assertFalse(list(root.glob('*.tmp')))

    def exercise(self,running,heartbeat=None):
        from types import SimpleNamespace
        with tempfile.TemporaryDirectory() as base:
            root=Path(base);bridge=object.__new__(UxpBridge)
            bridge.transport=SimpleNamespace(folder=root)
            bridge.ui_theme='dark';bridge.ui_font_size='small'
            bridge._application=Mock(side_effect=AssertionError('Status must not acquire COM'))
            if heartbeat is not None:(root/'probe-last.json').write_text(json.dumps(heartbeat),'utf-8')
            with patch('backend.uxp_management.photoshop_running',side_effect=running if isinstance(running,Exception) else None,return_value=running) as presence:
                result=bridge._status()
            bridge._application.assert_not_called()
            return result,presence.call_count

    def test_lost_plugin_observes_process_only(self):
        result,calls=self.exercise(True)
        self.assertTrue(result['connected']);self.assertIsNone(result['document'])
        self.assertIn('等待 UXP',result['message']);self.assertEqual(calls,1)

    def test_closed_host_has_no_com_connection_attempt(self):
        result,calls=self.exercise(False)
        self.assertFalse(result['connected']);self.assertIsNone(result['document']);self.assertEqual(calls,1)

    def test_process_observation_failure_stays_unavailable(self):
        result,_=self.exercise(OSError('snapshot unavailable'))
        self.assertFalse(result['connected']);self.assertIsNone(result['document'])

    def test_fresh_plugin_metadata_retains_document_and_theme(self):
        result,calls=self.exercise(False,{'ui_theme':'light','ui_font_size':'large','document_name':'Current.psd'})
        self.assertEqual(result['document'],'Current.psd');self.assertEqual(result['ui_theme'],'light')
        self.assertEqual(result['ui_font_size'],'large');self.assertEqual(calls,0)

class UxpPublicationTests(unittest.TestCase):
    def test_partial_heartbeat_recovers_before_single_menu_publication(self):
        from types import SimpleNamespace
        with tempfile.TemporaryDirectory() as base:
            root=Path(base);bridge=UxpBridge(root/'tasks.json',root/'config.json')
            bridge.transport=SimpleNamespace(folder=root,config=root/'config.json')
            bridge.transport.config.write_text(json.dumps({'token':'a'*64}),'utf-8')
            heartbeat=root/'probe-last.json';heartbeat.write_text('','utf-8')
            def finish_overwrite(_):heartbeat.write_text('{"session":"new-session","probe_version":"0.3.21"}','utf-8')
            try:
                with patch('backend.uxp_bridge.time.sleep',side_effect=finish_overwrite) as pause,patch('backend.uxp_bridge.publish_request',wraps=publish_request) as publish:
                    result=bridge.request_menu_context(9)
                request=json.loads((root/'menu-context-request.json').read_text('utf-8'))
                self.assertEqual(request['session'],'new-session');self.assertEqual(result['session'],'new-session')
                self.assertEqual(result['id'],request['id']);self.assertEqual(publish.call_count,1)
                self.assertNotIn('shape_not_before_ms',request)
                self.assertEqual(pause.call_count,1);self.assertFalse((root/'uxp-pending.json').exists())
            finally:bridge.executor.shutdown(wait=True)

    def test_persistent_partial_heartbeat_is_bounded_and_does_not_publish(self):
        from types import SimpleNamespace
        with tempfile.TemporaryDirectory() as base:
            root=Path(base);bridge=UxpBridge(root/'tasks.json',root/'config.json')
            bridge.transport=SimpleNamespace(folder=root,config=root/'config.json')
            (root/'probe-last.json').write_text('{','utf-8')
            request=root/'menu-context-request.json';request.write_text('previous','utf-8')
            try:
                with patch('backend.uxp_bridge.time.sleep') as pause,patch('backend.uxp_bridge.publish_request') as publish:
                    with self.assertRaises(json.JSONDecodeError):bridge.request_menu_context(9)
                self.assertEqual(pause.call_count,7);publish.assert_not_called()
                self.assertEqual(request.read_text('utf-8'),'previous');self.assertFalse((root/'uxp-pending.json').exists())
            finally:bridge.executor.shutdown(wait=True)

    def test_heartbeat_valid_has_no_delay_and_only_sharing_errors_retry(self):
        with tempfile.TemporaryDirectory() as base:
            root=Path(base);(root/'probe-last.json').write_text('{"session":"s"}','utf-8')
            with patch('backend.uxp_bridge.time.sleep') as pause:
                self.assertEqual(read_heartbeat(root),{'session':'s'});pause.assert_not_called()
            error=PermissionError('sharing');error.winerror=32
            with patch.object(Path,'read_text',side_effect=[error,'{"session":"current"}']),patch('backend.uxp_bridge.time.sleep') as pause:
                self.assertEqual(read_heartbeat(root),{'session':'current'});pause.assert_called_once_with(.004)
            with patch.object(Path,'read_text',side_effect=PermissionError('denied')),patch('backend.uxp_bridge.time.sleep') as pause:
                with self.assertRaises(PermissionError):read_heartbeat(root)
                pause.assert_not_called()

    def test_menu_request_sharing_retry_keeps_identity_expiry_and_deadline(self):
        from types import SimpleNamespace
        import os
        with tempfile.TemporaryDirectory() as base:
            root=Path(base);bridge=UxpBridge(root/'tasks.json',root/'config.json')
            bridge.transport=SimpleNamespace(folder=root,config=root/'config.json')
            bridge.transport.config.write_text(json.dumps({'token':'a'*64}),'utf-8')
            (root/'probe-last.json').write_text('{"session":"s","probe_version":"0.3.18"}','utf-8')
            original=os.replace;attempts=[];error=PermissionError('read handle');error.winerror=32
            def replace(a,b):
                attempts.append(Path(a).read_bytes())
                if len(attempts)<3:raise error
                return original(a,b)
            try:
                with patch('backend.uxp_bridge.os.replace',side_effect=replace),patch('backend.uxp_bridge.time.monotonic',return_value=10),patch('backend.uxp_bridge.time.time',return_value=100):
                    result=bridge.request_menu_context(7,shape_not_before_ms=100040)
                request=json.loads((root/'menu-context-request.json').read_text('utf-8'))
                self.assertEqual(result['id'],request['id']);self.assertEqual(result['deadline'],20)
                self.assertEqual(request['expires_at_ms'],110000)
                self.assertEqual(request['shape_not_before_ms'],100040)
                self.assertEqual(len(set(attempts)),1);self.assertEqual(result['epoch'],7)
                self.assertFalse(list(root.glob('*.tmp')))
            finally:bridge.executor.shutdown(wait=True)

    def test_failed_menu_request_preserves_previous_and_removes_temp(self):
        from types import SimpleNamespace
        with tempfile.TemporaryDirectory() as base:
            root=Path(base);bridge=UxpBridge(root/'tasks.json',root/'config.json')
            bridge.transport=SimpleNamespace(folder=root,config=root/'config.json')
            bridge.transport.config.write_text(json.dumps({'token':'a'*64}),'utf-8')
            (root/'probe-last.json').write_text('{"session":"s","probe_version":"0.3.18"}','utf-8')
            request=root/'menu-context-request.json';request.write_bytes(b'previous request')
            try:
                with patch('backend.uxp_bridge.os.replace',side_effect=PermissionError('denied')):
                    with self.assertRaises(PermissionError):bridge.request_menu_context(1)
                self.assertEqual(request.read_bytes(),b'previous request');self.assertFalse(list(root.glob('*.tmp')))
            finally:bridge.executor.shutdown(wait=True)

    def test_read_lock_retry_keeps_same_request_bytes(self):
        with tempfile.TemporaryDirectory() as base:
            source=Path(base)/'one-id.tmp';destination=Path(base)/'probe-request.json'
            source.write_bytes(b'same request id and token')
            error=PermissionError('read handle');error.winerror=5
            import os
            original=os.replace
            def replace(a,b):
                self.assertEqual(a,source)
                self.assertEqual(source.read_bytes(),b'same request id and token')
                if replace.calls<2:replace.calls+=1;raise error
                return original(a,b)
            replace.calls=0
            with patch('backend.uxp_bridge.os.replace',side_effect=replace):publish_request(source,destination)
            self.assertEqual(destination.read_bytes(),b'same request id and token')
            self.assertFalse(source.exists())
    def test_permanent_failure_preserves_old_request_and_removes_temp(self):
        with tempfile.TemporaryDirectory() as base:
            source=Path(base)/'one-id.tmp';destination=Path(base)/'probe-request.json'
            source.write_bytes(b'new');destination.write_bytes(b'old')
            with patch('backend.uxp_bridge.os.replace',side_effect=PermissionError('denied')):
                with self.assertRaises(PermissionError):publish_request(source,destination)
            self.assertEqual(destination.read_bytes(),b'old');self.assertFalse(source.exists())

class UxpDiscoveryTests(unittest.TestCase):
    def test_timed_out_text_read_keeps_its_identity_and_cannot_supply_the_retry(self):
        folder=self.heartbeat(24)
        self.transport.config.write_text('{"token":"test"}','utf-8')
        heartbeat_path=folder/'probe-last.json'
        heartbeat=json.loads(heartbeat_path.read_text('utf-8'))
        heartbeat.update(session='s',probe_version='0.3.138')
        heartbeat_path.write_text(json.dumps(heartbeat),'utf-8')
        original=None

        def receipt(request,text):
            response={key:request[key] for key in ('id','session','operation')}
            response.update(schema=1,phase='completed',text={'text':text})
            path=folder/('text-read-'+request['id']+'-response.json')
            path.write_text(json.dumps(response),'utf-8')
            return path

        def publish(source,destination):
            nonlocal original
            request=json.loads(source.read_text('utf-8'))
            self.assertTrue(request['text_read_receipt'])
            source.replace(destination)
            if original is None:
                original=request
            else:
                self.assertNotEqual(original['id'],request['id'])
                receipt(original,'old')
                receipt(request,'new')

        with patch('backend.uxp_bridge.publish_request',side_effect=publish) as published:
            self.transport.response_timeout=0
            with self.assertRaisesRegex(UxpResultUnknown,'未获回执'):
                self.transport.call('inspect',text_inspect=True,text_fast=True)
            archived=folder/('text-read-'+original['id']+'-request.json')
            self.assertEqual(json.loads(archived.read_text('utf-8')),original)
            self.transport.response_timeout=1
            result=self.transport.call('inspect',text_inspect=True,text_fast=True)
        self.assertEqual(published.call_count,2)
        self.assertEqual(result['text']['text'],'new')
        self.assertTrue(archived.exists())
        unknown=folder/('text-read-'+original['id']+'-unknown.json')
        self.assertEqual(json.loads(unknown.read_text('utf-8'))['phase'],'unknown')
        self.assertTrue((folder/('text-read-'+original['id']+'-response.json')).exists())
        self.assertFalse((folder/('text-read-'+result['id']+'-response.json')).exists())
        self.assertIsNone(self.transport.pending.value)

    def test_utf8_text_maximum_fits_wire_limit_without_disabling_byte_boundary(self):
        folder=self.heartbeat(26);self.transport.config.write_text(json.dumps({'token':'a'*64}),'utf-8')
        (folder/'probe-last.json').write_text(json.dumps({'session':'s','probe_version':'0.3.59','photoshop_version':'26.0.0','plugin_time_ms':time.time()*1000}),'utf-8')
        self.transport.pending.storage=self.transport.storage;self.transport.task_id='b'*32
        with patch('backend.uxp_bridge.publish_request') as publish:
            with self.assertRaisesRegex(ValueError,'协议长度'):self.transport.call('inspect',extra='猫'*3000)
            publish.assert_not_called()
        params={'revision':'s:1','find':'猫'*200,'replacement':'鸟'*500}
        def publish(source,destination):
            raw=source.read_bytes();request=json.loads(raw)
            self.assertLessEqual(len(raw),4096);self.assertIn('猫',raw.decode('utf-8'));self.assertEqual(request['text'],params)
            response={k:request[k] for k in ('id','session','operation')};response.update(schema=1,phase='completed',result={'verified':True})
            (folder/('result-'+request['id']+'.json')).write_text(json.dumps(response),'utf-8');source.replace(destination)
        with patch('backend.uxp_bridge.publish_request',side_effect=publish) as published:
            response=self.transport.call('set_label',command='text.replace',target={'session':'s','document_id':1,'active_layer_id':2,'layer_ids':[2]},text=params)
        self.assertTrue(response['result']['verified']);self.assertEqual(published.call_count,1)

    def test_long_split_stages_the_full_plan_with_its_request_identity(self):
        folder=self.heartbeat(26)
        self.transport.config.write_text(json.dumps({'token':'a'*64}),'utf-8')
        heartbeat=folder/'probe-last.json'
        heartbeat.write_text(json.dumps({'session':'s','probe_version':'0.3.157','photoshop_version':'26.0.0','plugin_time_ms':time.time()*1000}),'utf-8')
        self.transport.pending.storage=self.transport.storage
        self.transport.task_id='b'*32
        target={'session':'s','document_id':1,'active_layer_id':2,'layer_ids':[2]}
        params={'revision':'s:1','value':'猫'*1024+'\\r猫','origins':list(range(1027)),'breaks':[1025,1026],'layout':'original','count':2}
        def publish(source,destination):
            request=json.loads(source.read_bytes())
            self.assertLessEqual(source.stat().st_size,4096)
            self.assertTrue(request['external_text'])
            self.assertEqual(request['text'],{'revision':params['revision']})
            data=json.loads((folder/('text-object-input-'+request['id']+'.json')).read_text('utf-8'))
            self.assertEqual(data,{**{k:request[k] for k in ('id','session','operation','token')},'params':params})
            response={k:request[k] for k in ('id','session','operation')}
            response.update(schema=1,phase='completed',result={'verified':True})
            (folder/('result-'+request['id']+'.json')).write_text(json.dumps(response),'utf-8')
            source.replace(destination)
        with patch('backend.uxp_bridge.publish_request',side_effect=publish):
            self.assertTrue(self.transport.call('set_label',command='text.split',target=target,text=params)['result']['verified'])

    def test_dimension_inspection_binds_receipt_and_never_republishes_on_timeout(self):
        from backend.uxp_bridge import UxpResultUnknown
        folder=self.heartbeat(24)
        self.transport.config.write_text(json.dumps({'token':'a'*64}),'utf-8')
        heartbeat=folder/'probe-last.json'
        heartbeat.write_text(json.dumps({**json.loads(heartbeat.read_text('utf-8')),'probe_version':'0.3.321','session':'s'}),'utf-8')
        for change in ({'session':'old'},{'schema':3},{'operation':'capture'},{'phase':'accepted'},None):
            def publish(source,destination):
                request=json.loads(source.read_text('utf-8'))
                source.replace(destination)
                if change is not None:
                    reply=dict(id=request['id'],session='s',schema=1,operation='inspect',phase='completed')
                    reply.update(change)
                    (folder/'probe-response.json').write_text(json.dumps(reply),'utf-8')
            with self.subTest(change=change),patch('backend.uxp_bridge.publish_request',side_effect=publish) as sent:
                with self.assertRaisesRegex(UxpResultUnknown if change is None else RuntimeError,
                                            '未获回执' if change is None else '身份不符'):
                    self.transport.call('inspect',dimension_inspect=True,timeout=.15)
                sent.assert_called_once()

    def test_dimension_canvas_uses_private_receipt_and_never_replays_unknown(self):
        from backend.uxp_bridge import UxpResultUnknown
        folder=self.heartbeat(24)
        self.transport.config.write_text(json.dumps({'token':'a'*64}),'utf-8')
        heartbeat=folder/'probe-last.json'
        heartbeat.write_text(json.dumps({**json.loads(heartbeat.read_text('utf-8')),'probe_version':'0.3.325','session':'s'}),'utf-8')
        for case in ('ok','text','stale','bad_ack','missing'):
            version='0.3.325' if case=='ok' else '0.3.327'
            heartbeat.write_text(json.dumps({**json.loads(heartbeat.read_text('utf-8')),'probe_version':version}),'utf-8')
            def publish(source,destination):
                request=json.loads(source.read_text('utf-8'))
                self.assertTrue(request['dimension_receipt'])
                source.replace(destination)
                prefix='dimension-'+request['id']
                reply=dict(id=request['id'],session='s',schema=1,operation='inspect',phase='completed',probe_version=version)
                (folder/'probe-response.json').write_text(json.dumps(reply),'utf-8')
                ack=dict(reply,phase='started',readonly=False)
                if case=='bad_ack':ack['session']='old'
                (folder/(prefix+'-started.json')).write_text(json.dumps(ack),'utf-8')
                if case=='stale':reply['session']='old'
                if case!='missing':(folder/(prefix+'-response.json')).write_text(json.dumps(reply),'utf-8')
            with self.subTest(case=case),patch('backend.uxp_bridge.publish_request',side_effect=publish) as sent:
                field='dimension_canvas' if case=='ok' else 'text_canvas'
                def read():return self.transport.call('inspect',**{field:{'revision':'r','history':6}},timeout=.15)
                if case in ('ok','text'):
                    self.assertEqual(read()['phase'],'completed')
                    self.assertFalse(list(folder.glob('dimension-*.json')))
                else:
                    with self.assertRaisesRegex((RuntimeError,UxpResultUnknown),'未获回执|身份不符'):read()
                sent.assert_called_once()
        unknown,=folder.glob('dimension-*-unknown.json')
        state=json.loads(unknown.read_text('utf-8'))
        self.assertEqual(state['stage'],'modal')
        self.assertNotIn('token',state['request'])

    def test_only_matching_terminal_read_failure_proves_request_exit(self):
        from backend.uxp_bridge import UxpRequestFailed, publish_request
        folder=self.heartbeat(24);self.transport.config.write_text('{"token":"test"}','utf-8')
        for mismatch in (None,'session','operation','phase'):
            def publish(source,destination):
                request=json.loads(source.read_text('utf-8'));publish_request(source,destination)
                response={k:request[k] for k in ('id','session','operation')}
                response.update(phase='failed',error='Known test failure')
                if mismatch:response[mismatch]='different'
                (folder/'probe-response.json').write_text(json.dumps(response),'utf-8')
            with self.subTest(mismatch=mismatch),patch('backend.uxp_bridge.publish_request',side_effect=publish):
                try:self.transport.call('inspect')
                except RuntimeError as error:self.assertEqual(isinstance(error,UxpRequestFailed),mismatch is None)
                else:self.fail('Failure response unexpectedly succeeded')

    def test_direct_caps_rejects_old_session_unsupported_or_conflicting_binding(self):
        folder=self.heartbeat(24);self.transport.config.write_text(json.dumps({'token':'a'*64}),'utf-8')
        heartbeat=json.loads((folder/'probe-last.json').read_text('utf-8'));heartbeat.update(probe_version='0.3.34',session='s')
        (folder/'probe-last.json').write_text(json.dumps(heartbeat),'utf-8')
        for extra in ({'capture_session':'old'},{'command':'layer.new'},{'target':{}},{'capture_current':'true'}):
            payload={'capture_current':True,'capture_session':'s','command':'selectAbove',**extra}
            with self.assertRaises((ValueError,RuntimeError)):self.transport.call('set_label',**payload)
            self.assertFalse((folder/'probe-request.json').exists());self.assertIsNone(self.transport.pending.value)

    def test_mask_edit_rejects_old_plugin_before_publication(self):
        folder=self.heartbeat(24)
        heartbeat=json.loads((folder/'probe-last.json').read_text('utf-8'));heartbeat.update(probe_version='0.3.19',session='s')
        (folder/'probe-last.json').write_text(json.dumps(heartbeat),'utf-8')
        self.transport.config.write_text(json.dumps({'token':'a'*64}),'utf-8')
        with self.assertRaisesRegex(RuntimeError,'0.3.20'):
            self.transport.call('set_label',command='shape.paint',paint={'mask':{'feather':0,'density':100}},target={'session':'s'})
        self.assertFalse((folder/'probe-request.json').exists());self.assertIsNone(self.transport.pending.value)
        heartbeat['probe_version']='0.3.29'
        (folder/'probe-last.json').write_text(json.dumps(heartbeat),'utf-8')
        with self.assertRaisesRegex(RuntimeError,'0.3.31'):
            self.transport.call('set_label',preview=object(),command='shape.preview',target={'session':'s'})
        self.assertFalse((folder/'probe-request.json').exists());self.assertIsNone(self.transport.pending.value)
    def test_preview_requires_supported_host_and_actual_redraw_capability_before_publication(self):
        folder=self.heartbeat(24)
        self.transport.config.write_text(json.dumps({'token':'a'*64}),'utf-8')
        for host,capability in [('24.0.1',True),('24.0.1',False),('24.1',False),('24.2.0',None),('25.5',False)]:
            heartbeat={'session':'s','probe_version':'0.3.31','photoshop_version':host,
                       'document_redraw_available':capability,'plugin_time_ms':time.time()*1000}
            (folder/'probe-last.json').write_text(json.dumps(heartbeat),'utf-8')
            # An advertised redraw API is usable regardless of the host's
            # release number. This fixture still predates the paint protocol.
            reason='UXP0.3.42' if capability is True else '缺少可用的画布重绘接口'
            with self.assertRaisesRegex(RuntimeError,reason):
                self.transport.call('set_label',preview=object(),command='shape.preview',target={'session':'s'})
            self.assertFalse((folder/'probe-request.json').exists());self.assertIsNone(self.transport.pending.value)

    def test_supported_preview_publishes_once_with_original_identity(self):
        from types import SimpleNamespace
        folder=self.heartbeat(26)
        self.transport.config.write_text(json.dumps({'token':'a'*64}),'utf-8')
        (folder/'probe-last.json').write_text(json.dumps({'session':'s','probe_version':'0.3.43',
            'photoshop_version':'26.0.0','document_redraw_available':True,'plugin_time_ms':time.time()*1000}),'utf-8')
        self.transport.pending.storage=self.transport.storage
        self.transport.task_id='b'*32
        preview=SimpleNamespace(bind=Mock(),trace=False)
        def publish(source,destination):
            request=json.loads(source.read_text('utf-8'))
            response={k:request[k] for k in ('id','session','operation')}
            response.update(schema=1,phase='completed',result={'verified':True})
            (folder/('result-'+request['id']+'.json')).write_text(json.dumps(response),'utf-8')
            source.replace(destination)
        with patch('backend.uxp_bridge.publish_request',side_effect=publish) as published, patch('backend.uxp_management.photoshop_running',return_value=False) as presence:
            result=self.transport.call('set_label',preview=preview,command='shape.preview',target={'session':'s'})
        presence.assert_not_called()
        self.assertTrue(result['result']['verified']);self.assertEqual(published.call_count,1)
        preview.bind.assert_called_once()
        self.assertEqual(self.transport.pending.value['id'],result['id'])

    def test_native_no_document_change_still_records_actual_script_exit(self):
        folder=self.heartbeat(24)
        self.transport.config.write_text(json.dumps({'token':'a'*64}),'utf-8')
        heartbeat=json.loads((folder/'probe-last.json').read_text('utf-8'))
        heartbeat.update(session='s',probe_version='0.3.100')
        (folder/'probe-last.json').write_text(json.dumps(heartbeat),'utf-8')
        self.transport.pending.storage=self.transport.storage
        self.transport.task_id='e'*32
        executed={}
        def publish(source,destination):
            request=json.loads(source.read_text('utf-8'))
            ready={**{k:request[k] for k in ('id','session','operation','token')},'schema':1,'phase':'prepared'}
            (folder/('legacy-prepared-'+request['id']+'.json')).write_text(json.dumps(ready),'utf-8')
            source.replace(destination)
        def native(folder,request,ready):
            executed['id']=request['id']
            outcome={**{k:request[k] for k in ('id','session','operation','token')},'schema':1,'phase':'failed','error':'source font missing','not_executed':True}
            (folder/('result-'+request['id']+'.json')).write_text(json.dumps(outcome),'utf-8')
            return json.dumps(outcome)
        with patch('backend.uxp_bridge.publish_request',side_effect=publish):
            with self.assertRaisesRegex(RuntimeError,'source font missing'):
                self.transport.call('set_label',native_preview=native,command='text.object',text={'revision':'r'},target={'session':'s'})
        exited=json.loads((folder/('legacy-exited-'+executed['id']+'.json')).read_text('utf-8'))
        self.assertEqual(exited['engine'],'standalone-extendscript')
        self.assertTrue(exited['exited']);self.assertNotIn('not_started',exited)

    def test_stalled_com_after_cancel_keeps_one_request_and_records_only_real_exit(self):
        import threading
        from types import SimpleNamespace
        from backend.com_call import ComCall, BoundScript
        folder=self.heartbeat(24)
        self.transport.config.write_text(json.dumps({'token':'a'*64}),'utf-8')
        (folder/'probe-last.json').write_text(json.dumps({'session':'s','probe_version':'0.3.255',
            'photoshop_version':'24.0.1','legacy_preview_available':True,'document_redraw_available':False,
            'plugin_time_ms':time.time()*1000}),'utf-8')
        self.transport.pending.storage=self.transport.storage
        self.transport.task_id='c'*32
        self.transport.terminal_timeout=.2
        preview=SimpleNamespace(bind=Mock(),trace=False,terminal_requested_at=None)
        release=threading.Event()
        starts=[]
        def publish(source,destination):
            request=json.loads(source.read_text('utf-8'))
            ready={**{k:request[k] for k in ('id','session','operation','token')},'schema':1,'phase':'prepared'}
            (folder/('legacy-prepared-'+request['id']+'.json')).write_text(json.dumps(ready),'utf-8')
            source.replace(destination)
        def script(app,path,request,ready):
            starts.append(request['id'])
            preview.terminal_requested_at=time.perf_counter()
            self.assertTrue(release.wait(3))
            return json.dumps({**ready,'phase':'failed','error':'cancelled'})
        call=ComCall('native',object)
        try:
            with patch('backend.uxp_bridge.publish_request',side_effect=publish) as published, \
                    patch('backend.uxp_management.photoshop_running',return_value=True):
                with self.assertRaises(UxpResultUnknown):
                    self.transport.call('set_label',preview=preview,native_preview=BoundScript(call,script),
                                        command='shape.legacy.preview',target={'session':'s'})
                published.assert_called_once()
            pending=self.transport.pending
            self.assertEqual(starts,[pending.value['id']])
            self.assertEqual(pending.snapshot()['phase'],'exit-unconfirmed')
            self.assertFalse(pending.execution_has_exited())
        finally:
            release.set()
            call.close()
        self.transport.native_future.result(2)
        self.assertTrue((folder/('legacy-exited-'+starts[0]+'.json')).exists())
        self.assertTrue(pending.execution_has_exited())
        self.assertEqual(pending.snapshot()['phase'],'awaiting-result')
        self.assertTrue(pending.matches_disk())
        self.assertIsNone(pending.read_result())

    def test_host_exit_without_matching_preview_terminal_keeps_unknown_request(self):
        from types import SimpleNamespace
        folder=self.heartbeat(26)
        self.transport.config.write_text(json.dumps({'token':'a'*64}),'utf-8')
        (folder/'probe-last.json').write_text(json.dumps({'session':'s','probe_version':'0.3.43',
            'photoshop_version':'26.0.0','document_redraw_available':True,'plugin_time_ms':time.time()*1000}),'utf-8')
        self.transport.pending.storage=self.transport.storage
        self.transport.task_id='c'*32
        with patch('backend.uxp_management.photoshop_running',return_value=False):
            with self.assertRaises(UxpResultUnknown):
                self.transport.call('set_label',preview=SimpleNamespace(bind=Mock(),trace=False),command='shape.preview',target={'session':'s'})
        self.assertIsNotNone(self.transport.pending.value)
        self.assertTrue((folder/'probe-request.json').exists())

    def test_stack_edits_require_matching_live_plugin_before_publication(self):
        folder=self.heartbeat(24)
        self.transport.config.write_text(json.dumps({'token':'a'*64}),'utf-8')
        for version,session in [('0.3.243','s'),('0.3.244','old')]:
            (folder/'probe-last.json').write_text(json.dumps({'session':'s','probe_version':version,
                'photoshop_version':'24.0.1','plugin_time_ms':time.time()*1000}),'utf-8')
            for payload in [dict(command='gradient.effect',effect_gradient={'stack':[]}),
                            dict(command='shape.preview',preview=object(),effect_stack_v1=True)]:
                with patch('backend.uxp_bridge.publish_request') as publish:
                    with self.assertRaisesRegex(RuntimeError,'0.3.244'):
                        self.transport.call('set_label',target={'session':session},**payload)
                    publish.assert_not_called()
                self.assertIsNone(self.transport.pending.value)

        (folder/'probe-last.json').write_text(json.dumps({'session':'s','probe_version':'0.3.246',
            'photoshop_version':'24.0.1','plugin_time_ms':time.time()*1000}),'utf-8')
        with patch('backend.uxp_bridge.publish_request') as publish:
            with self.assertRaisesRegex(RuntimeError,'0.3.247'):
                self.transport.call('set_label',target={'session':'s'},command='gradient.effect',effect_gradient={'stack':[]})
            publish.assert_not_called()

    def test_overlay_progress_negotiates_at_publication_without_shrinking_paint_limit(self):
        folder=self.heartbeat(25)
        self.transport.pending.storage=self.transport.storage
        self.transport.task_id='b'*32
        self.transport.config.write_text(json.dumps({'token':'a'*64}),'utf-8')
        target={'session':'s','document_id':7,'active_layer_id':9,'layer_ids':[9]}
        def stage(version='0.3.339',trace=False,pad=0):
            (folder/'probe-last.json').write_text(json.dumps({'session':'s','probe_version':version,
                'photoshop_version':'25.5.1','document_redraw_available':True,
                'plugin_time_ms':time.time()*1000}),'utf-8')
            preview=Mock(trace=trace,creating_overlay=False,can_clear_overlays=False)
            paint={'revision':'effect-1','fill':{'kind':'gradient','name':'x'*pad}}
            with patch('backend.uxp_bridge.publish_request',side_effect=RuntimeError('stop before publication')):
                with self.assertRaisesRegex(RuntimeError,'stop before publication'):
                    self.transport.call('set_label',preview=preview,command='shape.preview',
                                        target=target,paint=paint,effect_index=0)
            self.assertIsNone(self.transport.pending.value)
            self.assertFalse((folder/'probe-request.json').exists())
            return preview.bind.call_args.args[1]
        combined=stage()
        self.assertIs(combined['effect_progress_v1'],True)
        self.assertNotIn('effect_progress_v1',stage('0.3.338'))
        self.assertNotIn('effect_progress_v1',stage(trace=True))
        from backend.mask_preview import overlay_bytes
        combined.pop('effect_progress_v1')
        full=stage(pad=16384-len(overlay_bytes(combined)))
        self.assertEqual(len(overlay_bytes(full)),16384)
        self.assertNotIn('effect_progress_v1',full)

    def test_overlay_commit_checks_compact_utf8_bytes_before_publication(self):
        folder=self.heartbeat(24)
        self.transport.config.write_text(json.dumps({'token':'a'*64}),'utf-8')
        (folder/'probe-last.json').write_text(json.dumps({'session':'s','probe_version':'0.3.317',
            'photoshop_version':'24.0.1','plugin_time_ms':time.time()*1000}),'utf-8')
        target={'session':'s','document_id':7,'active_layer_id':9,'layer_ids':[9]}
        stop=dict(rgb=[11,22,33],location=0,midpoint=50,source='userStop')
        gradient=dict(kind='gradient',enabled=True,method='classic',options={'angle':90},
                      opacity_stops=[dict(opacity=100,location=0,midpoint=50)])
        def apply(count,layers):
            gradient['stops']=[dict(stop,location=round(4096*i/(count-1))) for i in range(count)]
            entry=dict(source=0,mode='normal',enabled=True,opacity=92,name='高'*64,gradient=gradient)
            self.transport.call('set_label',command='gradient.effect',target=target,
                effect_gradient=dict(revision='effect-1',gradient=gradient,stack=[entry]*layers),
                before_publish=Mock(side_effect=RuntimeError('reached guard')))
        with patch('backend.uxp_bridge.publish_request') as publish:
            with self.assertRaisesRegex(RuntimeError,'reached guard'):
                apply(31,5)
            with self.assertRaisesRegex(ValueError,'协议长度'):
                apply(32,6)
            publish.assert_not_called()
        self.assertIsNone(self.transport.pending.value)

    def test_fractional_native_fill_and_stroke_fit_without_json_padding(self):
        folder=self.heartbeat(25)
        self.transport.config.write_text(json.dumps({'token':'a'*64}),'utf-8')
        (folder/'probe-last.json').write_text(json.dumps({'session':'s','probe_version':'0.3.318',
            'photoshop_version':'25.5.1','plugin_time_ms':time.time()*1000}),'utf-8')
        target=dict(session='s',document_id=7,active_layer_id=9,layer_ids=[9])
        native=dict(model='cmyk',values=[27.75123456789012,19.633789012345678,12.971234567890123,19.134567890123456])
        gradient=dict(enabled=True,kind='gradient',method='perceptual',
            options=dict(style='diamond',angle=73.82,scale=100,smoothness=4096),
            stops=[dict(native=native,location=round(4096*i/31),origin=i,source='userStop',midpoint=50) for i in range(32)],
            opacity_stops=[dict(opacity=83.74256789123456,midpoint=50,location=round(4096*i/31)) for i in range(32)])
        paint=dict(revision='qa',fill=gradient,stroke=dict(gradient,width=7))
        self.assertGreater(len(json.dumps(paint)),16384)
        with patch('backend.uxp_bridge.publish_request') as publish:
            with self.assertRaisesRegex(RuntimeError,'reached guard'):
                self.transport.call('set_label',command='shape.paint',target=target,paint=paint,
                    before_publish=Mock(side_effect=RuntimeError('reached guard')))
            with self.assertRaisesRegex(ValueError,'协议长度'):
                self.transport.call('set_label',command='shape.paint',target=target,
                    paint=dict(paint,revision='x'*1500))
            publish.assert_not_called()
        self.assertIsNone(self.transport.pending.value)

    def test_overlay_order_requires_supported_live_session_before_publication(self):
        folder=self.heartbeat(24)
        self.transport.config.write_text(json.dumps({'token':'a'*64}),'utf-8')
        for version,session in [('0.3.239','s'),('0.3.240','old')]:
            (folder/'probe-last.json').write_text(json.dumps({'session':'s','probe_version':version,
                'photoshop_version':'24.0.1','plugin_time_ms':time.time()*1000}),'utf-8')
            for payload in [dict(command='gradient.effect',effect_gradient={'order':[1,0]}),
                            dict(command='shape.preview',preview=object(),multi_edit=True,reorder=True)]:
                with patch('backend.uxp_bridge.publish_request') as publish:
                    with self.assertRaisesRegex(RuntimeError,'0.3.240'):
                        self.transport.call('set_label',target={'session':session},**payload)
                    publish.assert_not_called()
                self.assertFalse((folder/'probe-request.json').exists())
                self.assertIsNone(self.transport.pending.value)

    def test_solid_preview_requires_gradient_capable_executor_before_any_request(self):
        folder=self.heartbeat(26)
        self.transport.config.write_text(json.dumps({'token':'a'*64}),'utf-8')
        (folder/'probe-last.json').write_text(json.dumps({'session':'s','probe_version':'0.3.41',
            'photoshop_version':'26.0.0','document_redraw_available':True,'plugin_time_ms':time.time()*1000}),'utf-8')
        for command in ('shape.paint','shape.preview'):
            with patch('backend.uxp_bridge.publish_request') as publish:
                with self.assertRaisesRegex(RuntimeError,'0.3.42'):
                    self.transport.call('set_label',preview=object(),command=command,
                        paint={'fill':{'kind':'solid','enabled':True,'rgb':[12,34,56]}},target={'session':'s'})
                publish.assert_not_called()
            self.assertFalse((folder/'probe-request.json').exists());self.assertIsNone(self.transport.pending.value)

        (folder/'probe-last.json').write_text(json.dumps({'session':'s','probe_version':'0.3.41',
            'photoshop_version':'24.0.1','document_redraw_available':False,'legacy_preview_available':True,
            'plugin_time_ms':time.time()*1000}),'utf-8')
        native=Mock()
        with self.assertRaisesRegex(RuntimeError,'0.3.42'):
            self.transport.call('set_label',preview=object(),native_preview=native,
                command='shape.legacy.preview',target={'session':'s'})
        native.assert_not_called();self.assertFalse((folder/'probe-request.json').exists());self.assertIsNone(self.transport.pending.value)

    def test_batch_masks_reject_old_plugin_before_publication(self):
        folder=self.heartbeat(24)
        heartbeat=json.loads((folder/'probe-last.json').read_text('utf-8'));heartbeat.update(probe_version='0.3.34',session='s')
        (folder/'probe-last.json').write_text(json.dumps(heartbeat),'utf-8')
        self.transport.config.write_text(json.dumps({'token':'a'*64}),'utf-8')
        for command in ('shape.paint','shape.preview','shape.legacy.preview'):
            with self.assertRaisesRegex(RuntimeError,'0.3.35'):
                self.transport.call('set_label',command=command,target={'session':'s'},paint={'mask_batch':True})
        self.assertFalse((folder/'probe-request.json').exists());self.assertIsNone(self.transport.pending.value)

    def test_mapped_text_plan_rejects_old_executor_before_publication(self):
        folder=self.heartbeat(24)
        heartbeat=json.loads((folder/'probe-last.json').read_text('utf-8'));heartbeat.update(probe_version='0.3.70',session='s')
        (folder/'probe-last.json').write_text(json.dumps(heartbeat),'utf-8')
        self.transport.config.write_text(json.dumps({'token':'a'*64}),'utf-8')
        for command in ('text.replace','text.split'):
            with self.assertRaisesRegex(RuntimeError,'0.3.71'):
                self.transport.call('set_label',command=command,target={'session':'s'},text={'value':'x'})
        self.assertFalse((folder/'probe-request.json').exists());self.assertIsNone(self.transport.pending.value)

    def test_list_metadata_rejects_old_executor_before_publication(self):
        folder=self.heartbeat(24)
        heartbeat=json.loads((folder/'probe-last.json').read_text('utf-8'));heartbeat.update(session='s',probe_version='0.3.80')
        (folder/'probe-last.json').write_text(json.dumps(heartbeat),'utf-8');self.transport.config.write_text(json.dumps({'token':'a'*64}),'utf-8')
        with self.assertRaisesRegex(RuntimeError,'0.3.81'):
            self.transport.call('set_label',command='text.replace',target={'session':'s'},text={'value':'same','list_xmp':'<x/>'})
        self.assertFalse((folder/'probe-request.json').exists());self.assertIsNone(self.transport.pending.value)

    def test_native_text_object_rejects_browser_only_executor_before_publication(self):
        folder=self.heartbeat(24)
        heartbeat=json.loads((folder/'probe-last.json').read_text('utf-8'))
        heartbeat.update(session='s',probe_version='0.3.99')
        (folder/'probe-last.json').write_text(json.dumps(heartbeat),'utf-8')
        self.transport.config.write_text(json.dumps({'token':'a'*64}),'utf-8')
        with self.assertRaisesRegex(RuntimeError,'0.3.100'):
            self.transport.call('set_label',native_preview=Mock(),command='text.object',text={'revision':'r'},target={'session':'s'})
        self.assertFalse((folder/'probe-request.json').exists());self.assertIsNone(self.transport.pending.value)

    def test_split_rejects_old_geometry_executor_before_publication(self):
        folder=self.heartbeat(24)
        heartbeat=json.loads((folder/'probe-last.json').read_text('utf-8'));heartbeat.update(session='s')
        self.transport.config.write_text(json.dumps({'token':'a'*64}),'utf-8')
        for previous in ('0.3.76','0.3.77'):
            heartbeat['probe_version']=previous;(folder/'probe-last.json').write_text(json.dumps(heartbeat),'utf-8')
            for params in ({'value':'a\rb','layout':'lines'},{'value':'a\rb','layout':'original'},{'breaks':[2,3]}):
                with self.assertRaisesRegex(RuntimeError,'0.3.78'):
                    self.transport.call('set_label',command='text.split',target={'session':'s'},text=params)
        self.assertFalse((folder/'probe-request.json').exists());self.assertIsNone(self.transport.pending.value)

    def test_extended_labels_require_same_host_capability_before_publication(self):
        folder=self.heartbeat(24)
        heartbeat=json.loads((folder/'probe-last.json').read_text('utf-8'));heartbeat.update(session='s')
        self.transport.config.write_text(json.dumps({'token':'a'*64}),'utf-8')
        for executor,host,capability in [('0.3.78','25.2',True),('0.3.79','25.1',1),('0.3.79','25.2',None),('0.3.79','26.0',False)]:
            heartbeat.update(probe_version=executor,photoshop_version=host,extended_label_colors=capability)
            (folder/'probe-last.json').write_text(json.dumps(heartbeat),'utf-8')
            for color in ('seafoam','indigo','magenta','fuchsia'):
                with self.assertRaisesRegex(RuntimeError,'未提交修改'):
                    self.transport.call('set_label',command='label',color=color,target={'session':'s'})
                self.assertFalse((folder/'probe-request.json').exists());self.assertIsNone(self.transport.pending.value)

    def test_split_requires_baseline_unit_executor_before_publication(self):
        folder=self.heartbeat(24)
        heartbeat=json.loads((folder/'probe-last.json').read_text('utf-8'));heartbeat.update(session='s')
        self.transport.config.write_text(json.dumps({'token':'a'*64}),'utf-8')
        for previous in ('0.3.78','0.3.79'):
            heartbeat['probe_version']=previous;(folder/'probe-last.json').write_text(json.dumps(heartbeat),'utf-8')
            for params in ({'value':'a\rb','layout':'lines'},{'value':'a\rb','layout':'original'},{'breaks':[2,3]}):
                with self.assertRaisesRegex(RuntimeError,'0.3.80'):
                    self.transport.call('set_label',command='text.split',target={'session':'s'},text=params)
        self.assertFalse((folder/'probe-request.json').exists());self.assertIsNone(self.transport.pending.value)

    def test_split_commit_unknown_keeps_durable_request_fenced_after_reopen(self):
        from backend.uxp_recovery import PendingUxp

        folder=self.heartbeat(24)
        self.transport.config.write_text(json.dumps({'token':'a'*64}),'utf-8')
        heartbeat=folder/'probe-last.json'
        heartbeat.write_text(json.dumps({**json.loads(heartbeat.read_bytes()),'probe_version':'0.3.200',
                                         'session':'s'}),'utf-8')
        self.transport.pending.storage=self.transport.storage
        self.transport.task_id='b'*32
        target={'session':'s','document_id':1,'active_layer_id':2,'layer_ids':[2]}
        args={'command':'text.split','target':target,'text':{'revision':'r','breaks':[2,3]}}
        message='Error: 文字拆分提交结果待核对'

        def publish(source,destination):
            request=json.loads(source.read_bytes())
            self.assertEqual(request['command'],'text.split')
            response={key:request[key] for key in ('id','session','operation')}
            response.update(schema=1,phase='failed',result_unknown=True,error=message)
            (folder/('result-'+request['id']+'.json')).write_text(json.dumps(response),'utf-8')
            source.replace(destination)

        with patch('backend.uxp_bridge.publish_request',side_effect=publish) as published:
            with self.assertRaisesRegex(UxpResultUnknown,'文字拆分提交结果待核对'):
                self.transport.call('set_label',**args)
            original=self.transport.pending.value
            reopened=PendingUxp(self.transport.pending.path,self.transport.storage)
            self.assertEqual(reopened.value,original)
            self.assertIsNone(reopened.read_result())
            self.assertEqual(reopened.read_result(allow_unknown=True)['error'],message)
            self.transport.pending=reopened
            with self.assertRaisesRegex(RuntimeError,'上一项 UXP 结果待核对'):
                self.transport.call('set_label',**args)
            published.assert_called_once()

    def test_layer_move_requires_218_for_observation_and_write(self):
        folder=self.heartbeat(24)
        self.transport.config.write_text(json.dumps({'token':'a'*64}),'utf-8')
        self.transport.pending.storage=self.transport.storage
        self.transport.task_id='b'*32
        target=dict(session='s',document_id=1,active_layer_id=2,layer_ids=[2])
        move=dict(source_ids=[1],target_ids=[2],placement='before')
        requests=[('inspect',{'layer_move':{'mode':'mark'}}),
                  ('set_label',dict(command='layer.moveToTarget',target=target,move=move))]
        path=folder/'probe-last.json'
        heartbeat=json.loads(path.read_text('utf-8'))
        def publish(source,destination):
            request=json.loads(source.read_text('utf-8'))
            response={key:request[key] for key in ('id','session','operation')}
            response.update(schema=1,phase='completed',result={'verified':True,'count':1})
            filename='probe-response.json' if request['operation']=='inspect' else 'result-'+request['id']+'.json'
            (folder/filename).write_text(json.dumps(response),'utf-8')
            source.replace(destination)
        with patch('backend.uxp_bridge.publish_request',side_effect=publish) as published:
            for version in ('0.3.168','0.3.169','0.3.217','0.3.218'):
                path.write_text(json.dumps({**heartbeat,'probe_version':version,'session':'s'}),'utf-8')
                for operation, params in requests:
                    if version!='0.3.218':
                        with self.assertRaisesRegex(RuntimeError,'0.3.218'):
                            self.transport.call(operation,**params)
                        published.assert_not_called()
                        self.assertIsNone(self.transport.pending.value)
                    else:
                        self.assertEqual(self.transport.call(operation,**params)['result']['count'],1)
            self.assertEqual(published.call_count,2)
            receipt=self.transport.pending.value
            result_path=folder/('result-'+receipt['id']+'.json')
            response=json.loads(result_path.read_text('utf-8'))
            response['result']['count']=0
            result_path.write_text(json.dumps(response),'utf-8')
            self.assertIsNone(self.transport.pending.read_result())
            self.assertTrue(self.transport.pending.read_result(allow_unknown=True)['result_unknown'])
            with self.assertRaisesRegex(RuntimeError,'上一项'):
                self.transport.call('set_label',**requests[1][1])
            self.assertEqual(published.call_count,2)

    def test_smart_conversion_rejects_old_plugin_before_publication(self):
        folder=self.heartbeat(24)
        heartbeat=json.loads((folder/'probe-last.json').read_text('utf-8'));heartbeat.update(probe_version='0.3.17',session='s')
        (folder/'probe-last.json').write_text(json.dumps(heartbeat),'utf-8')
        self.transport.config.write_text(json.dumps({'token':'a'*64}),'utf-8')
        with self.assertRaisesRegex(RuntimeError,'0.3.18'):
            self.transport.call('set_label',command='convertSmartObject',target={'session':'s'})
        self.assertFalse((folder/'probe-request.json').exists());self.assertIsNone(self.transport.pending.value)
    def test_individual_smart_rejects_old_plugin_before_publication(self):
        folder=self.heartbeat(24)
        heartbeat=json.loads((folder/'probe-last.json').read_text('utf-8'));heartbeat.update(probe_version='0.3.64',session='s')
        (folder/'probe-last.json').write_text(json.dumps(heartbeat),'utf-8')
        self.transport.config.write_text(json.dumps({'token':'a'*64}),'utf-8')
        with self.assertRaisesRegex(RuntimeError,'0.3.65'):
            self.transport.call('set_label',command='convertSmartObjectsIndividually',target={'session':'s'})
        self.assertFalse((folder/'probe-request.json').exists());self.assertIsNone(self.transport.pending.value)
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory()
        self.transport=UxpTransport(Path(self.temp.name)/'config.json')
        self.transport.storage=Path(self.temp.name)/'PHSP'
    def tearDown(self):self.temp.cleanup()
    def heartbeat(self,major,age=0):
        folder=self.transport.storage/str(major)/'External/com.15100px.menu.offline-probe/PluginData'
        folder.mkdir(parents=True)
        (folder/'probe-last.json').write_text(json.dumps({'probe_version':'0.3.0','photoshop_version':str(major)+'.0.1','plugin_time_ms':time.time()*1000-age}))
        return folder
    def test_discovers_new_host_and_ignores_stale_old_host(self):
        self.heartbeat(24,60000)
        expected=self.heartbeat(26)
        self.assertEqual(self.transport.folder,expected)
    def test_multiple_hosts_reject_instead_of_choose_wrong_document(self):
        self.heartbeat(24);self.heartbeat(26)
        with self.assertRaises(RuntimeError):_ = self.transport.folder
    def test_missing_or_future_heartbeat_not_ready(self):
        with self.assertRaises(RuntimeError):_ = self.transport.folder
        self.heartbeat(24,-60000)
        with self.assertRaises(RuntimeError):_ = self.transport.folder

    def test_manifest_floor_hosts_are_discovered_without_extending_legacy_preview(self):
        folder=self.heartbeat(23)
        for host in ('23.3.0','23.5.0','24.0.0'):
            p=folder/'probe-last.json';v=json.loads(p.read_text('utf-8'));v['photoshop_version']=host;p.write_text(json.dumps(v),'utf-8')
            self.assertEqual(self.transport.folder,folder)

    def test_live_protocol_not_host_version_controls_discovery(self):
        folder=self.heartbeat(22)
        p=folder/'probe-last.json'
        for host in ('20.0','23.2.9',None,'unknown'):
            v=json.loads(p.read_text('utf-8'))
            v['photoshop_version']=host
            p.write_text(json.dumps(v),'utf-8')
            self.assertEqual(self.transport.folder,folder)

class UxpBridgeTests(unittest.IsolatedAsyncioTestCase):
    async def test_cached_table_layout_rejects_host_source_drift_before_native_write(self):
        from backend import table_pdf
        model={'schema':3,'canvas':{'width':100,'height':100,'resolution':72,'mode':'RGB','depth':8,
                                   'profile':'sRGB IEC61966-2.1'},
               'table':[['甲\n乙'],['尾']],'style':{'wrap':True,'font_size':10,'row_weights':[1,3]}}
        shape={'bounds':[0,0,25,240],'path':'0 0 m\n25 0 l\n25 10 l\nh\nf\n',
               'height':240,'line_count':2,'advance':25,'baseline':85}
        with patch.object(table_pdf,'_wrapped_outlines',return_value=[shape,shape]):
            compiled=table_pdf.prepare_wrap(model)
        folder=Path(self.temp.name)
        payload={'revision':'r','cells':model['table'],'layout':{'width':100,'height':100},'style':model['style']}
        identity={'id':'stable-layout','session':'test','operation':'set_label','token':'fixture',
                  'expires_at_ms':int(time.time()*1000)+10000}
        canvas=dict(model['canvas'])
        def dispatch(op,**kwargs):
            if op=='capture':return {'target':self.target}
            self.assertEqual(kwargs['target'],self.target)
            self.assertNotIn('table_layout',kwargs['text'])
            result=kwargs['native_preview'](folder,identity,{'prepared':{
                'kind':'new-table','before_xmp':'','source':{'schema':3,'canvas':canvas,'table':model['table']}}})
            if identity['id']=='stable-layout':
                self.assertEqual(result,'verified')
            else:
                rejected=json.loads(result)
                self.assertTrue(rejected['not_executed'])
                self.assertFalse(rejected['result_unknown'])
                self.assertIn('预览不一致',rejected['error'])
            return {'result':{'verified':True}}
        self.bridge.transport.call.side_effect=dispatch
        with patch('backend.com_worker.IsolatedApplication.__call__',return_value=Mock()), \
             patch.object(table_pdf,'_wrapped_outlines',side_effect=AssertionError('geometry was remeasured')), \
             patch('backend.text_object_native.invoke',return_value='verified') as invoke:
            await self.bridge.execute_text_object(self.target,payload,table_layout=compiled)
            invoke.assert_called_once()
            self.assertTrue((folder/'text-object-stable-layout.pdf').exists())
            self.assertEqual(invoke.call_args.args[4]['style']['row_weights'],[1,3])
            identity['id']='weights-drifted'
            await self.bridge.execute_text_object(self.target,{**payload,'style':{**model['style'],'row_weights':[3,1]}},
                                                  table_layout=compiled)
            self.assertEqual(invoke.call_count,1)
            self.assertFalse((folder/'text-object-weights-drifted.pdf').exists())
            identity['id']='drifted-layout'
            canvas['profile']='Adobe RGB (1998)'
            await self.bridge.execute_text_object(self.target,payload,table_layout=compiled)
            self.assertEqual(invoke.call_count,1)
            self.assertFalse((folder/'text-object-drifted-layout.pdf').exists())

    async def test_legacy_list_updates_use_original_renderer_under_the_same_reservation(self):
        from copy import deepcopy
        from backend import text_list,text_object
        from tests.test_text_list import OPTIONS
        from tests.test_text_object import SOURCE
        source=deepcopy(SOURCE)
        source.update(schema=2,renderer='list-v1')
        xml=text_object.write('',source).replace('</rdf:Description>',
            f'<pxText:render xmlns:pxText="{text_object.NAMESPACE}">{"a"*64}</pxText:render></rdf:Description>')
        edited=deepcopy(SOURCE)
        tag=text_list.write(source['layer']['xmp'],OPTIONS)
        value=edited['layer']['text']['textKey']
        args={'revision':'r','value':value,'count':0,'origins':list(range(len(value.encode('utf-16-le'))//2+1)),
              'list_xmp':tag,'object_render':'a'*64,'object_source':source}
        fixture=Path(self.temp.name)
        ident={'id':'legacy-list','session':'test','operation':'set_label','token':'fixture','expires_at_ms':int(time.time()*1000)+10000}
        def dispatch(op,**options):
            if op=='capture':return {'target':self.target}
            self.assertNotIn('list_layout',options['text'])
            self.assertNotIn('list_xmp',options['text'])
            output=options['native_preview'](fixture,ident,{'prepared':{
                'kind':'smart-object','before_render':'a'*64,'before_xmp':xml,'source':edited}})
            self.assertEqual(output,'verified')
            return {'result':{'verified':True}}
        self.bridge.transport.call.side_effect=dispatch
        with patch('backend.com_worker.IsolatedApplication.__call__',return_value=Mock()), \
             patch('backend.text_object_render.render',return_value=fixture/'isolated.pdf') as render, \
             patch('backend.text_object_native.invoke',return_value='verified') as invoke:
            await self.bridge.execute_text_object(self.target,args)
        render.assert_called_once()
        model=render.call_args.args[0]
        self.assertEqual((model['schema'],model['renderer'],model['layer']['xmp']),(2,'list-v1',tag))
        self.assertEqual(text_object.read(invoke.call_args.args[5]),model)
        self.assertEqual(invoke.call_args.args[3]['prepared']['legacy_list_route'],'edge-list-v1')
        self.assertEqual(render.call_args.args[2],ident['id'])
        with self.assertRaisesRegex(ValueError,'隔离文档'):
            await self.bridge.execute_text_object(self.target,args,_migrate_legacy=True)

    async def test_certified_public_list_uses_one_reserved_native_placement(self):
        from copy import deepcopy
        from backend import text_object,text_list
        from backend.legacy_mixed_acceptance import DIGESTS,locked_assets
        assets=locked_assets(Path(__file__).resolve().parents[1]/'tools/fixtures/list-v1-mixed',72)
        source=json.loads(assets['source.json']);value=source['layer']['text']['textKey']
        before=text_object.write('',source).replace('</rdf:Description>',
            '<pxText:render xmlns:pxText="'+text_object.NAMESPACE+'">'+DIGESTS[72][2]+'</pxText:render></rdf:Description>')
        planned=deepcopy(source);planned.pop('renderer');planned['schema']=1
        migrated=deepcopy(planned);migrated['layer']['xmp']=text_list.mark_vector(source['layer']['xmp'])
        fixture=Path(self.temp.name)
        params={'revision':'r','value':value,'count':0,'origins':list(range(len(value)+1)),
                'object_render':DIGESTS[72][2],'object_source':source}
        request={'id':'1'*32,'session':'test','operation':'set_label','token':'t','command':'text.object',
                 'target':self.target,'expires_at_ms':int(time.time()*1000)+4000}
        def dispatch(operation,**options):
            if operation=='capture':return {'target':self.target}
            result=options['native_preview'](fixture,request,{'prepared':{
                'kind':'smart-object','before_render':DIGESTS[72][2],'before_xmp':before,'source':planned}})
            self.assertEqual(result,'verified')
            return {'result':{'verified':True}}
        self.bridge.transport.call.side_effect=dispatch
        with patch('backend.com_worker.IsolatedApplication.__call__',return_value=Mock()), \
             patch('backend.legacy_list_update.candidate',return_value=(migrated,assets['source.pdf'])) as check, \
             patch('backend.text_object_render.render') as published, \
             patch('backend.text_object_native.invoke',return_value='verified') as invoke:
            await self.bridge.execute_text_object(self.target,params)
        check.assert_called_once();published.assert_not_called();invoke.assert_called_once()
        _,_,actual,ready,model,xmp=invoke.call_args.args
        self.assertEqual(actual['id'],request['id'])
        self.assertEqual(text_object.read(xmp),migrated)
        self.assertEqual(model,migrated)
        self.assertEqual(ready['prepared']['vector_pdf_sha256'],DIGESTS[72][2])
        self.assertEqual(ready['prepared']['legacy_list_route'],'native-list-v1')
        self.assertEqual((fixture/('text-object-'+request['id']+'.pdf')).read_bytes(),assets['source.pdf'])

    async def test_native_only_fixture_reuses_the_exact_historical_page_before_one_placement(self):
        from copy import deepcopy
        from backend import text_object,text_list
        from backend.legacy_mixed_acceptance import DIGESTS,locked_assets
        root=Path(__file__).resolve().parents[1]/'tools/fixtures/list-v1-mixed'
        folder=Path(self.temp.name)
        for dpi in (72,300):
            with self.subTest(dpi=dpi):
                assets=locked_assets(root,dpi)
                original=json.loads(assets['source.json'])
                digest=DIGESTS[dpi][2]
                before=text_object.write('',original).replace('</rdf:Description>',
                    f'<pxText:render xmlns:pxText="{text_object.NAMESPACE}">{digest}</pxText:render></rdf:Description>')
                planned=deepcopy(original);planned.pop('renderer');planned['schema']=1
                text=original['layer']['text']['textKey']
                params={'revision':'r','value':text,'count':0,'origins':list(range(len(text.encode('utf-16-le'))//2+1)),
                        'object_render':digest,'object_source':original}
                ident=f'{dpi:032x}'
                request={'id':ident,'session':'test','operation':'set_label','token':'t','command':'text.object',
                         'target':self.target,'expires_at_ms':int(time.time()*1000)+10000}
                app=Mock()
                def export(script):
                    self.assertIn('placedLayerExportContents',script)
                    self.assertNotIn('placedLayerReplaceContents',script)
                    data=assets['source.pdf']
                    (folder/('text-object-native-source-'+ident+'.pdf')).write_bytes(data)
                    return ident+'|'+str(len(data))
                app.DoJavaScript.side_effect=export
                def dispatch(operation,**options):
                    if operation=='capture':return {'target':self.target}
                    self.assertEqual(options['native_preview'](folder,request,{'prepared':{
                        'kind':'smart-object','before_render':digest,'before_xmp':before,'source':planned}}),'placed')
                    return {'result':{'verified':True}}
                self.bridge.transport.call.side_effect=dispatch
                with patch('backend.com_worker.IsolatedApplication.__call__',return_value=app), \
                     patch('backend.text_object_render.render') as edge, \
                     patch('backend.text_object_native.invoke',return_value='placed') as place:
                    await self.bridge.execute_text_object(self.target,params,_fixture_guard=lambda:None,_require_native_list=True)
                edge.assert_not_called();app.DoJavaScript.assert_called_once();place.assert_called_once()
                _,_,used,prepared,saved,xml=place.call_args.args
                self.assertEqual(used['id'],ident)
                self.assertEqual(text_object.read(before),original)
                self.assertEqual(text_object.read(xml),saved)
                self.assertEqual(saved['schema'],1)
                self.assertEqual(saved['layer']['text'],original['layer']['text'])
                self.assertTrue(text_list.legacy_vector(saved))
                self.assertIsNotNone(text_list.layout(saved['layer']['xmp']))
                self.assertEqual(prepared['prepared']['vector_pdf_sha256'],digest)
                self.assertEqual((folder/('text-object-'+ident+'.pdf')).read_bytes(),assets['source.pdf'])

    async def test_native_only_trial_stops_before_placement_when_equivalence_cannot_be_proved(self):
        from copy import deepcopy
        from backend import text_list,text_object
        from tests.test_text_object import SOURCE
        original=deepcopy(SOURCE);original.update(schema=2,renderer='list-v1')
        planned=deepcopy(SOURCE)
        digest='a'*64
        before=text_object.write('',original).replace('</rdf:Description>',
            f'<pxText:render xmlns:pxText="{text_object.NAMESPACE}">{digest}</pxText:render></rdf:Description>')
        text=planned['layer']['text']['textKey']
        params={'revision':'r','value':text,'count':0,'origins':list(range(len(text.encode('utf-16-le'))//2+1)),
                'object_render':digest,'object_source':original}
        folder=Path(self.temp.name)
        ident='1'*32
        request={'id':ident,'session':'test','operation':'set_label','token':'t','command':'text.object',
                 'target':self.target,'expires_at_ms':int(time.time()*1000)+10000}
        with self.assertRaisesRegex(ValueError,'隔离列表'):
            await self.bridge.execute_text_object(self.target,params,_require_native_list=True)

        def dispatch(operation,**options):
            if operation=='capture':return {'target':self.target}
            response=json.loads(options['native_preview'](folder,request,{'prepared':{
                'kind':'smart-object','before_render':digest,'before_xmp':before,'source':planned}}))
            self.assertEqual(response['phase'],'failed')
            self.assertTrue(response['not_executed'])
            self.assertFalse(response['result_unknown'])
            self.assertTrue(response['execution_exit']['not_started'])
            self.assertEqual(response['legacy_list_route'],'legacy-list-v1-not-executed')
            self.assertEqual(response['id'],ident)
            self.assertEqual(json.loads((folder/('legacy-result-'+ident+'.json')).read_text('utf-8')),response)
            self.assertFalse((folder/('text-object-'+ident+'.pdf')).exists())
            return {'result':{'verified':False}}
        self.bridge.transport.call.side_effect=dispatch
        with patch.dict('os.environ',{'PX_MENU_LIST_V1_NATIVE_TRIAL':'1'}), \
             patch('backend.com_worker.IsolatedApplication.__call__',return_value=Mock()), \
             patch('backend.legacy_list_update.candidate',return_value=None) as check, \
             patch('backend.text_object_render.render') as edge, \
             patch('backend.text_object_native.invoke') as place:
            await self.bridge.execute_text_object(self.target,params)
        check.assert_called_once();edge.assert_not_called();place.assert_not_called()
        self.assertTrue(check.call_args.kwargs['allow_list_change'])

    async def test_published_control_checks_prepared_source_inside_the_reserved_operation(self):
        from copy import deepcopy
        from hashlib import sha256
        from backend import text_object
        from backend.text_list_migration_acceptance import PUBLISHED,PublishedListControl
        from tests.test_text_object import SOURCE
        model=deepcopy(SOURCE);model.update(schema=2,renderer='list-v1')
        model['canvas']['resolution']=72
        canonical=sha256(text_object.source(model)).hexdigest()
        original_pdf=PUBLISHED[72][1];pinned_pdf=PUBLISHED[72][2]
        xml=text_object.write('',model).replace('</rdf:Description>',
            f'<pxText:render xmlns:pxText="{text_object.NAMESPACE}">{original_pdf}</pxText:render></rdf:Description>')
        value=model['layer']['text']['textKey']
        params={'revision':'r','value':value,'count':0,'origins':list(range(len(value.encode('utf-16-le'))//2+1)),
                'object_source':model,'object_render':original_pdf}
        work=Path(self.temp.name)
        source=deepcopy(model);source.pop('renderer');source['schema']=1
        assets=Path(__file__).resolve().parents[1]/'tools/fixtures/list-v1'
        with patch.dict(PUBLISHED,{72:(canonical,*PUBLISHED[72][1:])}):
            control=PublishedListControl(assets,72,model,original_pdf)
            with self.assertRaises(ValueError):
                await self.bridge.execute_text_object(self.target,params,_published_list_control=control)
            with self.assertRaises(ValueError):
                await self.bridge.execute_text_object(self.target,{**params,'published_list_control':'arbitrary.pdf'})
            for changed in (False,True):
                ident={'id':'drift' if changed else 'exact','session':'test','operation':'set_label','token':'fixture',
                       'expires_at_ms':int(time.time()*1000)+10000}
                def dispatch(op,**options):
                    if op=='capture':return {'target':self.target}
                    prepared={'source':deepcopy(source),'kind':'smart-object','before_xmp':xml,'before_render':original_pdf}
                    if changed:prepared['source']['layer']['name']='changed during preparation'
                    reply=options['native_preview'](work,ident,{'prepared':prepared})
                    if changed:
                        failed=json.loads(reply)
                        self.assertTrue(failed['not_executed'])
                        self.assertFalse(failed['result_unknown'])
                        self.assertFalse((work/'text-object-drift.pdf').exists())
                    else:
                        self.assertEqual(prepared['vector_pdf_sha256'],pinned_pdf)
                        self.assertEqual(prepared['source_sha256'],canonical)
                        self.assertEqual(sha256((work/'text-object-exact.pdf').read_bytes()).hexdigest(),pinned_pdf)
                    return {'result':{'verified':not changed}}
                self.bridge.transport.call.side_effect=dispatch
                with patch('backend.com_worker.IsolatedApplication.__call__',return_value=Mock()), \
                     patch('backend.text_object_render.render') as renderer, \
                     patch('backend.text_object_native.invoke',return_value='verified') as invoke:
                    await self.bridge.execute_text_object(self.target,params,_fixture_guard=lambda:None,
                                                          _published_list_control=control)
                renderer.assert_not_called()
                self.assertEqual(invoke.call_count,0 if changed else 1)

    async def test_split_callback_compares_the_captured_render_digest(self):
        from tests.test_text_object import SOURCE
        digest='a'*64
        params={'revision':'r','breaks':[5,9],'object_source':SOURCE,'object_render':digest}
        folder=Path(self.temp.name)
        request={'id':'split-test','session':'test','operation':'set_label','token':'fixture'}
        for observed in ('b'*64,digest):
            with self.subTest(observed=observed):
                def dispatch(operation,**options):
                    if operation=='capture':return {'target':self.target}
                    value=options['native_preview'](folder,request,{'prepared':{'before_render':observed,'before_xmp':''}})
                    if observed!=digest:
                        rejected=json.loads(value)
                        self.assertTrue(rejected['execution_exit']['not_started'])
                        self.assertIn('显示身份',rejected['error'])
                    return {'result':{'verified':True}}
                self.bridge.transport.call.side_effect=dispatch
                with patch('backend.com_worker.IsolatedApplication.__call__',return_value=Mock()), \
                     patch('backend.text_object.split_sources',return_value=[{},{}]), \
                     patch('backend.text_object_native.invoke') as invoke:
                    await self.bridge.execute_text_object(self.target,params)
                    self.assertEqual(invoke.call_count,int(observed==digest))

    async def test_owned_text_fixture_can_use_host_guard_without_weakening_menu_focus(self):
        params={'revision':'r','find':'old','replacement':'new'}
        self.bridge.focus_guard=Mock(side_effect=RuntimeError('Photoshop is not in the foreground'))
        with self.assertRaisesRegex(RuntimeError,'not in the foreground'):
            await self.bridge.execute_text_object(self.target,params)
        self.bridge.transport.call.assert_not_called()

        self.bridge._application.side_effect=None
        verify_fixture=Mock()
        with patch('backend.com_worker.IsolatedApplication.__call__',return_value=Mock()) as attach:
            await self.bridge.execute_text_object(self.target,params,_fixture_guard=verify_fixture)
        attach.assert_called_once_with()

        self.assertEqual(verify_fixture.call_count,2)
        self.bridge.focus_guard.assert_called_once()
        self.assertEqual(self.bridge.transport.call.call_args.kwargs['target'],self.target)

    async def test_direct_caps_one_request_preserves_actual_bound_target_in_history(self):
        root=Path(self.temp.name);self.bridge.transport.folder=root
        (root/'probe-last.json').write_text(json.dumps({'probe_version':'0.3.34','session':'test'}),'utf-8')
        self.bridge.transport.call.side_effect=None
        self.bridge.transport.call.return_value={'result':{'verified':True,'count':1},'captured_target':self.target}
        for action in ('selectAbove','selectBelow','extendAbove','extendBelow','copyStyle','pasteStyle'):
            self.bridge.transport.call.reset_mock()
            result=await self.bridge.execute(action,capture_current=True)
            self.bridge.transport.call.assert_called_once_with('set_label',capture_current=True,capture_session='test',command=action)
            self.assertEqual(result['target']['document_id'],1)
            self.assertEqual(self.bridge.tasks.get(result['task_id'])['target']['layer_ids'],[2])
            self.assertNotIn('capture_current',self.bridge.tasks.get(result['task_id'])['target'])

    async def test_direct_groups_use_only_a_recent_session_hint_never_a_cached_target(self):
        import time
        self.bridge.transport.call.side_effect=None
        self.bridge.transport.call.return_value={'result':{'verified':True,'count':1},'captured_target':self.target}
        for age,protocol,reused in ((0,(0,3,300),True),(2,(0,3,300),False),(0,(0,3,287),False)):
            self.bridge._clipboard_protocol_hint=(time.monotonic()-age,protocol,'test')
            with patch.object(self.bridge,'_observe_transport',return_value=(None,{'session':'test','probe_version':'0.3.300'})) as lookup:
                result=await self.bridge.execute('collapseGroups',capture_current=True)
                self.assertEqual(lookup.call_count,0 if reused else 1)
                self.bridge.transport.call.assert_called_with('set_label',capture_current=True,capture_session='test',command='collapseGroups')
                self.assertEqual(result['target']['layer_ids'],[2])

    async def test_direct_caps_older_plugin_uses_original_capture_and_menu_never_rebinds(self):
        root=Path(self.temp.name);self.bridge.transport.folder=root
        (root/'probe-last.json').write_text(json.dumps({'probe_version':'0.3.33','session':'test'}),'utf-8')
        await self.bridge.execute('selectAbove',capture_current=True)
        self.assertEqual([call.args[0] for call in self.bridge.transport.call.call_args_list],['capture','set_label'])
        self.bridge.transport.call.reset_mock()
        await self.bridge.execute('selectAbove',capture_current=True,frozen_target=self.target)
        self.bridge.transport.call.assert_called_once_with('set_label',target=self.target,command='selectAbove')

    async def test_direct_caps_missing_target_fails_closed_without_replay(self):
        root=Path(self.temp.name);self.bridge.transport.folder=root
        (root/'probe-last.json').write_text(json.dumps({'probe_version':'0.3.34','session':'test'}),'utf-8')
        self.bridge.transport.call.side_effect=None;self.bridge.transport.call.return_value={'result':{'verified':True}}
        with self.assertRaises(UxpResultUnknown):await self.bridge.execute('selectAbove',capture_current=True)
        self.assertTrue(self.bridge.busy);self.assertEqual(self.bridge.transport.call.call_count,1)
        with self.assertRaises(RuntimeError):await self.bridge.execute('selectBelow',capture_current=True)
        self.assertEqual(self.bridge.transport.call.call_count,1)

    async def asyncSetUp(self):
        self.temp=tempfile.TemporaryDirectory()
        self.bridge=UxpBridge(task_history=Path(self.temp.name)/'tasks.json')
        self.target={'session':'test','document_id':1,'active_layer_id':2,'layer_ids':[2]}
        self.bridge.transport=Mock()
        self.bridge.transport.call.side_effect=lambda op,**kw: {'target':self.target} if op=='capture' else {'result':{'count':1,'verified':True}}
        self.bridge._application=Mock(side_effect=AssertionError('COM writes forbidden'))
    async def asyncTearDown(self):
        await self.bridge.close();self.temp.cleanup()
    async def test_canvas_tool_accepts_style_only_for_valid_tool_and_verifies_receipt(self):
        from backend.commands import validate_command
        style={'fill':[1,2,3],'stroke':None,'width':1,'dash':'solid'}
        for bad in ({'width':True},{'stroke':[0,-1,0]},{'fill':None},{'width':float('nan')},{'command':'set'}):
            with self.assertRaises(ValueError):validate_command('tool.rectangle',{**style,**bad})
        with self.assertRaises(ValueError):validate_command('label.red',style)
        validate_command('tool.rectangle',style)
        pattern={'kind':'pattern','enabled':True,'name':'Leaves'}
        gradient={'kind':'gradient','enabled':True,'method':'linear','stops':[
            {'location':0,'rgb':[1,2,3]},{'location':4096,'rgb':[255,255,255]}]}
        for fill,stroke in ((pattern,gradient),(gradient,pattern)):
            validate_command('tool.ellipse',{**style,'fill':fill,'stroke':stroke})
        for bad in ({**pattern,'name':''},{**gradient,'stops':[]},{**pattern,'_target':[]}):
            with self.assertRaises(ValueError):validate_command('tool.line',{**style,'stroke':bad})
        self.bridge.transport.call.side_effect=lambda op,**kw: {'result':{'verified':True,'style_verified':True,'tool':'rectangleTool'}}
        await self.bridge.execute('tool.rectangle',frozen_target=self.target,tool_style=style)
        sent=self.bridge.transport.call.call_args.kwargs
        self.assertEqual(sent['tool_style'],style)
        self.assertEqual(sent['target']['active_layer_id'],2)
        self.assertNotIn('paint',sent)
        self.bridge.transport.call.reset_mock()
        await self.bridge.execute('tool.rectangle',frozen_target=self.target)
        self.assertNotIn('tool_style',self.bridge.transport.call.call_args.kwargs)
        self.bridge._application.assert_not_called()
    async def test_empty_menu_target_allows_creation_but_not_operations_on_layers(self):
        target=dict(self.target,layer_ids=[],active_layer_id=None)
        for action in ('layer.new','layer.solid','adjustment.curves'):
            await self.bridge.execute(action,frozen_target=target)
            self.assertEqual(self.bridge.transport.call.call_args.kwargs['target'],target)
        for action in ('layer.group','label.red','select'):
            with self.assertRaises(ValueError):await self.bridge.execute(action,frozen_target=target)
        for invalid in [dict(target,active_layer_id=2),{k:v for k,v in target.items() if k!='layer_ids'}]:
            with self.assertRaises(ValueError):await self.bridge.execute('layer.new',frozen_target=invalid)
        self.assertEqual(self.bridge.transport.call.call_count,3)

    async def test_empty_canvas_target_for_tool_commands(self):
        target=dict(self.target,layer_ids=[],active_layer_id=None)
        self.bridge.transport.call.side_effect=lambda op,**kw: {'result':dict(verified=True,tool='penTool',restored=True,shape_mode=True)}
        for read in (True,False):
            await self.bridge.execute('tool.pen',frozen_target=target,inspect_tool=read)
            sent=self.bridge.transport.call.call_args.kwargs['target']
            self.assertEqual(sent['layer_ids'],[])
            self.assertIsNone(sent['active_layer_id'])
        with self.assertRaises(ValueError):self.bridge._bind_menu_target(target)
        with self.assertRaises(ValueError):self.bridge._bind_menu_target(dict(target,active_layer_id=2),canvas_tool=True)

    async def test_canvas_shape_read_and_shape_pen_use_current_target(self):
        style={'fill':[107,72,84],'stroke':None,'width':1,'dash':'solid'}
        def respond(operation,**kw):
            self.assertEqual(operation,'set_label')
            self.assertEqual(kw['command'],'tool.pen')
            self.assertEqual(kw['target']['active_layer_id'],2)
            result={'verified':True,'tool':'penTool'}
            if kw.get('inspect_tool'):
                self.assertNotIn('tool_style',kw)
                result.update(restored=True,tool_style=style,style_source='sample')
            else:
                self.assertEqual(kw['style_source'],'sample')
                result.update(shape_mode=True,style_verified=True)
            return {'result':result}
        self.bridge.transport.call.side_effect=respond
        result=await self.bridge.execute('tool.pen',frozen_target=self.target,inspect_tool=True)
        self.assertEqual(json.loads(result['result'])['tool_style'],style)
        await self.bridge.execute('tool.pen',frozen_target=self.target,tool_style=style,style_source='sample')
        self.bridge._application.assert_not_called()

    async def test_shape_preparation_and_cancel_use_distinct_matching_receipts(self):
        def respond(operation,**kw):
            self.assertEqual(kw['target']['active_layer_id'],2)
            proof={'verified':True,'tool':'penTool','style_source':'prepared-id'}
            if kw.get('inspect_tool'):
                self.assertTrue(kw['prepare_tool'])
                proof.update(prepared=True,shape_mode=True)
            else:
                self.assertTrue(kw['cancel_tool'])
                self.assertEqual(kw['style_source'],'prepared-id')
                proof.update(restored=True)
            return {'id':'prepared-id' if kw.get('inspect_tool') else 'cancel-id','result':proof}
        self.bridge.transport.call.side_effect=respond
        await self.bridge.execute('tool.pen',frozen_target=self.target,inspect_tool=True,prepare_tool=True)
        await self.bridge.execute('tool.pen',frozen_target=self.target,cancel_tool=True,style_source='prepared-id')
        with self.assertRaises(ValueError):
            await self.bridge.execute('tool.pen',cancel_tool=True,style_source='prepared-id')
        self.assertEqual(self.bridge.transport.call.call_count,2)

    async def test_all_menu_actions_use_uxp(self):
        for action in ('label.red','label.none','color','select','moveToTop','moveToBottom'):
            result=await self.bridge.execute(action)
            self.assertEqual(result['target']['session'],'test')
            self.assertEqual(self.bridge.tasks.get(result['task_id'])['channel'],'uxp-local-files')
        self.bridge._application.assert_not_called()

    async def test_paused_fit_binds_gradient_selection_and_leaves_solo_alone(self):
        from backend.layer_frame import FramePreview
        for paused,solo in ((True,False),(False,False),(True,True)):
            preview=FramePreview(7,solo=solo)
            if paused:preview.gradient_target=self.target
            self.bridge.transport.call.reset_mock()
            await self.bridge.execute_frame(preview)
            calls=self.bridge.transport.call.call_args_list
            fast=paused and not solo
            self.assertEqual([item.args[0] for item in calls],['set_label'] if fast else ['capture','set_label'])
            self.assertEqual(calls[-1].kwargs.get('gradient_frame',False),fast)
            self.assertEqual(calls[-1].kwargs.get('return_gradient_view',False),fast)
            self.assertEqual(calls[-1].kwargs['target'],self.target)
            self.assertIs(calls[-1].kwargs['preview'],preview)

    async def test_navigation_restore_checks_readback_and_never_retries(self):
        guard=Mock()
        self.bridge.transport.call.side_effect=None
        self.bridge.transport.call.return_value={'result':{'verified':True,'view':{'tool':'zoomTool'}}}
        with self.assertRaisesRegex(RuntimeError,'恢复未确认'):
            await self.bridge.restore_gradient_tool(self.target,'zoomTool','moveTool',guard)
        self.bridge.transport.call.assert_called_once_with('set_label',command='gradient.restoreTool',
            target=self.target,navigation_tool='zoomTool',previous_tool='moveTool',before_publish=guard)
        guard.assert_called_once()
        self.bridge._application.assert_not_called()
    async def test_busy_rejects_even_when_enqueue_requested(self):
        self.bridge.busy=True
        with self.assertRaises(RuntimeError):await self.bridge.execute('label.red',enqueue=True)
        self.bridge.transport.call.assert_not_called()
    async def test_frozen_single_menu_uses_one_mutation_and_same_target(self):
        result=await self.bridge.execute('layer.new',frozen_target=self.target)
        self.assertEqual(result['target']['active_layer_id'],2)
        self.assertEqual(self.bridge.transport.call.call_count,1)
        self.assertEqual(self.bridge.transport.call.call_args.args,('set_label',))
        self.assertEqual(self.bridge.transport.call.call_args.kwargs['target'],self.target)

    async def test_native_text_creation_keeps_the_existing_text_replace_dispatch_and_frozen_anchor(self):
        payload={'revision':'r','value':'甲😀','origins':[0,0,0,0],'count':1,
                 'new_text':True,'position':[.25,.4],'box_size':[120,45]}
        await self.bridge.execute_text(self.target,payload,'text.replace')
        self.bridge.transport.call.assert_called_once_with('set_label',command='text.replace',target=self.target,text=payload)
        self.bridge._application.assert_not_called()
        with self.assertRaisesRegex(ValueError,'不使用旧图层草稿'):
            await self.bridge.execute_text(self.target,payload,'text.replace',proof_history=17)
    async def test_preview_2400_routes_by_loaded_executor_and_explicit_capability(self):
        folder=Path(self.temp.name);self.bridge.transport.folder=folder
        params={'revision':'r','fill':{'kind':'solid','enabled':True,'rgb':[12,34,56]},
                'stroke':{'kind':'solid','enabled':False,'rgb':[0,0,0],'width':1},
                'mask':{'feather':4.5,'density':77}}
        self.bridge._application=Mock(return_value=object())
        for host,plugin,capability,official,legacy in (
            ('24.0.0','0.3.44',True,False,True),('24.0.1','0.3.43',True,False,True),
            ('24.0.0','0.3.43',True,False,True),('24.0.0','0.3.44',False,False,False),
            ('23.5.0','0.3.44',True,False,True),('24.2.0','0.3.44',True,True,False)):
            (folder/'probe-last.json').write_text(json.dumps({'photoshop_version':host,'probe_version':plugin,
                'legacy_preview_available':capability,'document_redraw_available':official}),'utf-8')
            self.bridge._application.reset_mock();self.bridge.transport.call.reset_mock()
            with patch('backend.com_worker.IsolatedApplication.__call__',side_effect=self.bridge._application):
                await self.bridge.execute_shape(params,frozen_target=self.target,preview=object())
            self.bridge.transport.call.assert_called_once()
            call=self.bridge.transport.call.call_args.kwargs
            self.assertEqual(call['command'],'shape.legacy.preview' if legacy else 'shape.preview')
            self.assertEqual(call['target'],self.target)
            self.assertEqual(callable(call['native_preview']),legacy)
            self.assertEqual(self.bridge._application.call_count,int(legacy))
    async def test_inline_paint_skips_filter_even_when_loaded(self):
        from types import SimpleNamespace
        folder=Path(self.temp.name);self.bridge.transport.folder=folder
        params={'revision':'r','fill':{'kind':'solid','enabled':True,'rgb':[12,34,56]},
                'stroke':{'kind':'solid','enabled':False,'rgb':[0,0,0],'width':1}}
        for plugin,pulse in [('0.3.307',False),('0.3.308',True),('0.3.351',True)]:
            (folder/'probe-last.json').write_text(json.dumps(dict(photoshop_version='24.0.1',
                probe_version=plugin,legacy_preview_available=True,native_gradient_view_available=True,document_redraw_available=False)),'utf-8')
            preview=SimpleNamespace(gradient_overlay=False,menu_gradient_view=True,
                gradient_view=dict(matrix=[1,0,0,1,20,30],document=[240,240]))
            self.bridge.transport.call.reset_mock()
            with patch('backend.uxp_bridge.loaded_gradient_view',return_value=True):
                await self.bridge.execute_shape(params,frozen_target=self.target,preview=preview)
            self.bridge.transport.call.assert_called_once()
            call=self.bridge.transport.call.call_args.kwargs
            self.assertTrue(call['shape_view_v1'])
            self.assertEqual(call.get('gradient_view_pulse_v1',False),pulse)
            self.assertEqual(call['target'],self.target)

    async def test_docked_gradient_uses_pulse_even_when_filter_is_loaded(self):
        from types import SimpleNamespace
        folder=Path(self.temp.name);self.bridge.transport.folder=folder
        gradient={'kind':'gradient','enabled':True,'method':'classic',
                  'stops':[{'location':983,'rgb':[20,30,40]},{'location':4096,'rgb':[230,220,210]}]}
        solid={'kind':'solid','enabled':True,'rgb':[12,34,56]}
        for host in ('23.3.1','24.0.1'):
            for plugin in ('0.3.307','0.3.308','0.3.357'):
                (folder/'probe-last.json').write_text(json.dumps(dict(photoshop_version=host,
                    probe_version=plugin,legacy_preview_available=True,native_gradient_view_available=True,
                    document_redraw_available=False)),'utf-8')
                for channel in ('fill','stroke','effect'):
                    preview=SimpleNamespace(gradient_overlay=True,owner_hwnd=11,
                        gradient_view=dict(matrix=[1,0,0,1,20,30],document=[240,240]))
                    if channel=='effect':preview.effect_index=0
                    params=dict(revision='effect-1' if channel=='effect' else 'r',
                                fill=solid if channel=='stroke' else gradient,
                                stroke=dict(gradient if channel=='stroke' else solid,width=1))
                    self.bridge.transport.call.reset_mock()
                    with patch('backend.uxp_bridge.loaded_gradient_view',return_value=True) as probe:
                        await self.bridge.execute_shape(params,frozen_target=self.target,preview=preview)
                    self.bridge.transport.call.assert_called_once()
                    sent=self.bridge.transport.call.call_args.kwargs
                    self.assertEqual(sent['target'],self.target)
                    self.assertTrue(sent['gradient_view_v1'])
                    self.assertEqual(sent.get('gradient_view_pulse_v1',False),plugin!='0.3.307')
                    self.assertEqual(sent.get('gradient_view_extended_v1',False),plugin!='0.3.307')
                    self.assertEqual(probe.call_count,int(plugin=='0.3.307'))

    async def test_effect_gradient_preview_routes_via_redraw_document_on_uxp_03271(self):
        from types import SimpleNamespace
        folder=Path(self.temp.name);self.bridge.transport.folder=folder
        params={'revision':'effect-1',
                'fill':{'kind':'gradient','enabled':True,'method':'classic',
                        'stops':[{'location':0,'rgb':[0,0,0]},{'location':4096,'rgb':[255,255,255]}]},
                'stroke':{'kind':'solid','enabled':False,'rgb':[0,0,0],'width':0}}
        preview=SimpleNamespace(effect_index=0,effect_stack=[{'source':0,'enabled':True,'mode':'normal','opacity':100}],
                                gradient_overlay=False,multi_edit=False,can_reorder=False)
        (folder/'probe-last.json').write_text(json.dumps({
            'photoshop_version':'25.5.1','probe_version':'0.3.271','session':'test',
            'legacy_preview_available':False,'document_redraw_available':True}),'utf-8')
        await self.bridge.execute_shape(params,frozen_target=self.target,preview=preview)
        call=self.bridge.transport.call.call_args.kwargs
        self.assertEqual(call['command'],'shape.preview')
        self.assertEqual(call['effect_index'],0)
        self.assertTrue(call['effect_stack_v1'])
        self.assertNotIn('gradient_view_v1',call)
        self.assertIsNone(call['native_preview'])
        await asyncio.sleep(0)
        # Older UXP plugins (< 0.3.271) still fail closed cleanly.
        (folder/'probe-last.json').write_text(json.dumps({
            'photoshop_version':'25.5.1','probe_version':'0.3.270','session':'test',
            'legacy_preview_available':False,'document_redraw_available':True}),'utf-8')
        with self.assertRaisesRegex(RuntimeError,'叠加渐变视口不受支持'):
            await self.bridge.execute_shape(params,frozen_target=self.target,preview=preview)
    async def test_frozen_target_invalid_or_busy_never_publishes(self):
        with self.assertRaises(ValueError):await self.bridge.execute('layer.new',frozen_target={**self.target,'layer_ids':[2,3]})
        self.bridge.busy=True
        with self.assertRaises(RuntimeError):await self.bridge.execute('layer.new',frozen_target=self.target)
        self.bridge.transport.call.assert_not_called()
    async def test_confirmed_creation_publishes_new_selection_before_next_task(self):
        def call(op,**kw):
            anchor=kw['target']['active_layer_id']
            new=anchor+1
            return {'result':{'count':1,'verified':True,'layer_id':new},
                'layer_context':{'schema':1,'session':'test','document_id':1,
                    'layer_ids':[new],'kind':'pixel','mask':11,'quick_mask':127,
                    'plugin_time_ms':time.time()*1000}}
        self.bridge.transport.call.side_effect=call
        target=self.target
        for expected in (3,4):
            await self.bridge.execute('layer.new',frozen_target=target)
            self.assertFalse(self.bridge.busy)
            self.assertEqual(self.bridge.layer_context['layer_ids'],[expected])
            target={**self.target,'layer_ids':[expected],'active_layer_id':expected}
        self.assertEqual(self.bridge.transport.call.call_count,2)
    async def test_mismatched_receipt_context_cannot_retain_old_selection(self):
        self.bridge.layer_context={'kind':'pixel','layer_ids':[2],'mask':15}
        self.bridge.transport.call.return_value={'result':{'count':1,'verified':True}}
        self.bridge.transport.call.side_effect=None
        await self.bridge.execute('layer.new',frozen_target=self.target)
        self.assertEqual(self.bridge.layer_context['kind'],'unknown')
        self.assertEqual(self.bridge.layer_context['mask'],0)
    async def test_unknown_keeps_service_busy_no_fallback(self):
        def call(op,**kw):
            if op=='capture':return {'target':self.target}
            raise UxpResultUnknown('unknown')
        self.bridge.transport.call.side_effect=call
        with self.assertRaises(RuntimeError):await self.bridge.execute('label.red')
        await asyncio.sleep(0)
        self.assertTrue(self.bridge.busy)
        self.assertEqual(self.bridge.tasks.snapshot()['items'][0]['state'],'result-unknown')
        with self.assertRaises(RuntimeError):await self.bridge.execute('label.blue')

    async def test_restore_tab_chrome_checks_uxp_version_and_returns_receipt(self):
        root = Path(self.temp.name)
        self.bridge.transport.folder = root
        (root / 'probe-last.json').write_text(json.dumps({'probe_version': '0.3.271', 'session': 'test'}), 'utf-8')
        with self.assertRaisesRegex(RuntimeError, '0\\.3\\.272'):
            await self.bridge.restore_tab_chrome()
        self.bridge.transport.call.assert_not_called()

        (root / 'probe-last.json').write_text(json.dumps({'probe_version': '0.3.272', 'session': 'test'}), 'utf-8')
        self.bridge.transport.call.side_effect = None
        self.bridge.transport.call.return_value = {
            'tab_chrome': {'checked': True, 'restored': ['options', 'tools'], 'options_checked': True, 'tools_checked': True}
        }
        res = await self.bridge.restore_tab_chrome()
        self.bridge.transport.call.assert_called_once_with('inspect', restore_tab_chrome=True, expected_session='test', timeout=3.0)
        self.assertEqual(res['restored'], ['options', 'tools'])
