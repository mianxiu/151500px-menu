"""Read-side reuse never authorizes writes or renews snapshot freshness."""
import json,tempfile,time,unittest
from pathlib import Path
from unittest.mock import patch
from backend.uxp_bridge import UxpTransport,UxpBridge,publish_request
from backend.layer_context import validate

class ObservationCacheTests(unittest.TestCase):
    def test_observer_wake_is_only_a_hint_after_publication(self):
        token=self.folder/'observer-wake.txt'
        for name in ('menu-context-request.json','input-tool-request.json','layer-search-request.json'):
            temp=self.folder/'request.tmp'
            temp.write_text('request')
            previous=token.read_text() if token.exists() else ''
            publish_request(temp,self.folder/name)
            self.assertNotEqual(previous,token.read_text())
            self.assertEqual(len(token.read_text()),16)
        temp.write_text('fresh')
        with patch.object(Path,'write_text',side_effect=PermissionError):
            publish_request(temp,self.folder/name)
        self.assertEqual((self.folder/name).read_text(),'fresh')
        self.assertFalse(temp.exists())

    def setUp(self):
        self.temp=tempfile.TemporaryDirectory();self.root=Path(self.temp.name)
        self.transport=UxpTransport(self.root/'config.json');self.transport.storage=self.root/'PHSP'
        self.folder=self.host('24')
    def tearDown(self):self.temp.cleanup()
    def host(self,name,session='s',age=0):
        folder=self.transport.storage/name/'External/com.15100px.menu.offline-probe/PluginData';folder.mkdir(parents=True,exist_ok=True)
        (folder/'probe-last.json').write_text(json.dumps({'session':session,'probe_version':'0.3.48',
            'photoshop_version':'24.2.0','plugin_time_ms':time.time()*1000-age}),'utf-8')
        return folder
    def test_read_binding_reuses_discovery_but_writes_always_detect_second_host(self):
        with patch('backend.uxp_bridge.time.monotonic',return_value=100),patch.object(self.transport,'_discover',wraps=self.transport._discover) as discover:
            for _ in range(50):self.assertEqual(self.transport.observe()[0],self.folder)
            self.assertEqual(discover.call_count,1)
            self.host('25')
            with self.assertRaisesRegex(RuntimeError,'多个'):_=self.transport.folder
            self.assertEqual(discover.call_count,2)
        with patch('backend.uxp_bridge.time.monotonic',return_value=101):
            with self.assertRaisesRegex(RuntimeError,'多个'):self.transport.observe()
    def test_publication_reuses_only_current_sole_host_and_live_session(self):
        session='1796649891361-a'
        self.host('24',session=session)
        with patch('backend.uxp_bridge.single_photoshop_identity',return_value=(31,1796649800000)) as host, \
             patch('backend.uxp_bridge.photoshop_identity',return_value=(31,1796649800000)), \
             patch.object(self.transport,'_discover',wraps=self.transport._discover) as discover:
            self.assertEqual(self.transport.menu_binding()[1]['session'],session)
            self.assertEqual(self.transport.menu_binding()[1]['session'],session)
            self.assertEqual(discover.call_count,1)
            host.assert_called_once_with()
            self.host('24',session='1796649891400-b')
            with self.assertRaisesRegex(RuntimeError,'会话'):
                self.transport.menu_binding()
            self.assertEqual(self.transport.menu_binding()[1]['session'],'1796649891400-b')
            self.assertEqual(discover.call_count,2)
            self.host('25',session='1796649891500-c')
            with self.assertRaisesRegex(RuntimeError,'多个'):
                self.transport.menu_binding()
            self.assertEqual(discover.call_count,3)

    def test_extra_expired_folder_does_not_mask_session_change(self):
        self.host('24',session='1796649891361-a')
        self.host('25',age=60000)
        with patch('backend.uxp_bridge.single_photoshop_identity',return_value=(31,1796649800000)):
            self.transport.menu_binding()
            self.host('24',session='1796649891400-b')
            with self.assertRaisesRegex(RuntimeError,'会话'):self.transport.menu_binding()
            self.assertEqual(self.transport.menu_binding()[1]['session'],'1796649891400-b')

    def test_heartbeat_gap_cannot_rebind_a_new_session_in_the_same_folder(self):
        session='1796649891361-a'
        self.host('24',session=session)
        with patch('backend.uxp_bridge.single_photoshop_identity',return_value=(31,1796649800000)), \
             patch('backend.uxp_bridge.photoshop_identity',return_value=(31,1796649800000)):
            self.transport.menu_binding()
            fresh={'session':'1796649891400-b','probe_version':'0.3.48','plugin_time_ms':time.time()*1000}
            with patch('backend.uxp_bridge.read_heartbeat',side_effect=[FileNotFoundError(),fresh]):
                with self.assertRaisesRegex(RuntimeError,'会话'):self.transport.menu_binding()
            self.assertIsNone(self.transport.pending.value)
            self.assertFalse((self.folder/'probe-request.json').exists())

    def test_multi_install_heartbeat_gap_has_one_read_only_recheck(self):
        session='1796649891361-a'
        self.host('24',session=session)
        self.host('25',age=60000)
        with patch('backend.uxp_bridge.single_photoshop_identity',return_value=(31,1796649800000)), \
             patch.object(self.transport,'_plugin_folders',wraps=self.transport._plugin_folders) as scans, \
             patch('backend.uxp_bridge.time.sleep') as pause:
            self.transport.menu_binding()
            self.transport.menu_binding()
            self.assertEqual(scans.call_count,2)
            pause.assert_not_called()
            (self.folder/'probe-last.json').unlink()
            pause.side_effect=lambda _:self.host('24',session=session)
            self.assertEqual(self.transport.menu_binding()[1]['session'],session)
            pause.assert_called_once_with(.004)
            self.assertEqual(scans.call_count,4)
            self.assertIsNone(self.transport.pending.value)
            self.assertFalse((self.folder/'probe-request.json').exists())

    def test_multi_install_recheck_rejects_changed_or_unavailable_target(self):
        session='1796649891361-a'
        for failure in ('missing','expired','future','session','process','multiple'):
            with self.subTest(failure=failure), \
                 patch('backend.uxp_bridge.single_photoshop_identity',return_value=(31,1796649800000)) as pid, \
                 patch('backend.uxp_bridge.time.sleep') as pause:
                self.host('24',session=session)
                self.host('25',age=60000)
                self.transport.menu_binding()
                (self.folder/'probe-last.json').unlink()
                def change(_):
                    if failure=='missing':return
                    self.host('24',session='1796649891400-b' if failure=='session' else session,
                              age={'expired':60000,'future':-60000}.get(failure,0))
                    if failure=='process':pid.return_value=(31,1796649800001)
                    if failure=='multiple':self.host('25')
                pause.side_effect=change
                with self.assertRaises(RuntimeError):self.transport.menu_binding()
                pause.assert_called_once_with(.004)
                self.assertIsNone(self.transport.pending.value)
                self.assertFalse((self.folder/'probe-request.json').exists())

    def test_pid_reuse_or_access_denied_forces_discovery(self):
        self.host('24',session='1796649891361-a')
        for identity in (None,(31,1796649891401)):
            with patch('backend.uxp_bridge.single_photoshop_identity',return_value=(31,1796649800000)), \
                 patch('backend.uxp_bridge.photoshop_identity',return_value=identity), \
                 patch.object(self.transport,'_discover',wraps=self.transport._discover) as discover:
                self.transport.menu_binding()
                self.transport.menu_binding()
                self.assertEqual(discover.call_count,2)

    def test_main_transport_uses_one_heartbeat_before_pending_write(self):
        from backend.uxp_bridge import read_heartbeat
        from unittest.mock import Mock
        session='1796649891361-a'
        self.host('24',session=session)
        self.transport.config.write_text('{"token":"private"}','utf-8')
        original=read_heartbeat(self.folder)
        original['probe_version']='0.3.173'
        (self.folder/'probe-last.json').write_text(json.dumps(original),'utf-8')
        with patch('backend.uxp_bridge.single_photoshop_identity',return_value=(31,1796649800000)), \
             patch('backend.uxp_bridge.photoshop_identity',return_value=(31,1796649800000)), \
             patch('backend.uxp_bridge.read_heartbeat',wraps=read_heartbeat) as heartbeat:
            self.transport.menu_binding()
            heartbeat.reset_mock()
            fail=Mock(side_effect=RuntimeError('stop before pending'))
            with patch.object(self.transport.pending,'begin',fail):
                with self.assertRaisesRegex(RuntimeError,'stop before pending'):
                    self.transport.call('set_label',command='label',color='red',
                                        target={'session':session,'document_id':1,'active_layer_id':2,'layer_ids':[2]})
            heartbeat.assert_called_once_with(self.folder)
            self.assertFalse((self.folder/'probe-request.json').exists())

    def test_binding_reads_new_session_and_rejects_expired_lease(self):
        with patch('backend.uxp_bridge.time.monotonic',return_value=100):
            self.transport.observe();self.host('24',session='new')
            self.assertEqual(self.transport.observe()[1]['session'],'new')
            self.host('24',age=60000)
            with self.assertRaises(RuntimeError):self.transport.observe()
    def test_unchanged_layer_file_is_parsed_once_but_age_is_checked_every_time(self):
        bridge=UxpBridge(self.root/'tasks.json',self.root/'config.json');bridge.transport=self.transport
        source=self.folder/'layer-context.json'
        value={'schema':1,'session':'s','document_id':1,'layer_ids':[2],'kind':'pixel','mask':15,'quick_mask':127,'plugin_time_ms':time.time()*1000}
        value['extras']=[{'nested':[77]}]
        source.write_text(json.dumps(value),'utf-8');read=Path.read_text;layer_reads=[]
        def counted(path,*args,**kwargs):
            if path==source:layer_reads.append(path)
            return read(path,*args,**kwargs)
        try:
            with patch.object(Path,'read_text',counted), patch('backend.uxp_bridge.validate',wraps=validate) as checked:
                for _ in range(50):self.assertEqual(bridge.read_layer_context()['mask'],15)
                self.assertEqual(len(layer_reads),1)
                checked.assert_called_once()
                bridge.layer_context['layer_ids'].clear()
                bridge.layer_context['extras'][0]['nested'].clear()
                self.assertEqual(bridge.read_layer_context()['layer_ids'],[2])
                self.assertEqual(bridge.layer_context['extras'][0]['nested'],[77])
                with patch('backend.layer_context.time.time',return_value=time.time()+3):
                    self.assertEqual(bridge.read_layer_context()['mask'],0)
                self.assertEqual(len(layer_reads),1)
                value['mask']=2;source.write_text(json.dumps(value),'utf-8')
                self.assertEqual(bridge.read_layer_context()['mask'],2);self.assertEqual(len(layer_reads),2)
                self.host('24',session='new')
                self.assertEqual(bridge.read_layer_context()['mask'],0)
        finally:bridge.executor.shutdown(wait=True)
