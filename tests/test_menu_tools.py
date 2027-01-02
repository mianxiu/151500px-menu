import asyncio
import io
import json
import os
import subprocess
from tempfile import TemporaryDirectory
import time
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import AsyncMock, Mock, patch

from backend.menu_tools import MenuTools, document_view_from_gradient
from backend.text_tools import TextTools
from backend.layer_search import LayerSearch
from backend.desktop import Desktop, typeset_bounds
from backend.text_canvas import CanvasTargetChanged, CanvasUnavailable, connection, read as read_canvas, read_reference, valid_text_frame
from backend.paths import ROOT


class CanvasGeometryTests(unittest.TestCase):
    def test_dimension_dense_rgb_only_expands_exact_bound_frame(self):
        key='b'*32
        target={'session':'s','document_id':1,'active_layer_id':2}
        saved={'target':target,'revision':'r','canvas_history':3,'document':[2,1,72]}
        frame={'frame_id':key,'document_id':1,'layer_id':2,'history':3,'width':2,'height':1,
               'source_width':2,'source_height':1,'encoding':'rgb'}
        with TemporaryDirectory() as folder:
            bridge=Mock()
            bridge.transport.folder=folder
            bridge.transport.call.return_value={'id':key,'session':'s','result':frame}
            path=Path(folder)/('text-canvas-'+key+'.rgb')
            path.write_bytes(b'abcdef')
            with self.assertRaises(CanvasUnavailable):read_reference(bridge,saved)
            memory,_=read_reference(bridge,saved,dimension=True)
            with memory:self.assertEqual(memory[:],b'abc\xffdef\xff')
            self.assertFalse(path.exists())
            for invalid in (b'abcde',b'abcdefg'):
                path.write_bytes(invalid)
                with self.assertRaises(CanvasUnavailable):read_reference(bridge,saved,dimension=True)

    def test_dimension_png_thumbnail_checks_source_and_actual_size(self):
        key='a'*32
        target={'session':'s','document_id':1,'active_layer_id':2}
        saved={'target':target,'revision':'r','canvas_history':3,'document':[6240,4160,72]}
        frame={'frame_id':key,'document_id':1,'layer_id':2,'history':3,'width':1024,'height':683,
               'source_width':6240,'source_height':4160,'encoding':'png','restored':True}
        with TemporaryDirectory() as folder:
            bridge=Mock()
            bridge.transport.folder=folder
            bridge.transport.call.return_value={'id':key,'session':'s','result':frame}
            path=Path(folder)/('text-proof-'+key+'.png')
            header=b'\x89PNG\r\n\x1a\n\0\0\0\rIHDR'+(1024).to_bytes(4,'big')
            path.write_bytes(header+(683).to_bytes(4,'big'))
            with self.assertRaises(CanvasUnavailable):read_reference(bridge,saved)
            with self.assertRaises(CanvasTargetChanged):read_reference(bridge,{**saved,'document':[6241,4160,72]},dimension=True)
            memory,info=read_reference(bridge,saved,dimension=True)
            with memory:
                self.assertEqual((info['width'],info['height'],info['source_width'],info['source_height']),(1024,683,6240,4160))
            path.write_bytes(header+(682).to_bytes(4,'big'))
            with self.assertRaisesRegex(RuntimeError,'实际尺寸'):read_reference(bridge,saved,dimension=True)
            self.assertFalse(path.exists())

    def test_generator_connection_uses_limited_process_query_and_verifies_both_paths(self):
        code='a'*32
        ready={'version':3,'token':code,'photoshopPid':11,'pid':12}
        host=r'C:\Photoshop\Photoshop.exe'
        worker=r'C:\Photoshop\node.exe'
        with TemporaryDirectory() as runtime:
            state=Path(runtime)/'text-canvas';state.mkdir()
            (state/'ready.json').write_text(json.dumps(ready),'utf-8')
            (state/'pairing').write_text(code,'ascii')
            with patch('win32process.GetWindowThreadProcessId',return_value=(4,11)), \
                 patch('win32api.OpenProcess') as opened, \
                 patch('win32process.GetModuleFileNameEx',side_effect=(host,worker,host,r'C:\Other\node.exe')):
                self.assertEqual(connection(runtime,51),ready)
                self.assertIsNone(connection(runtime,51))
                self.assertEqual([call.args for call in opened.call_args_list],[(0x1000,False,11),(0x1000,False,12)]*2)

    def test_high_dpi_window_can_move_when_the_initial_size_fills_photoshop(self):
        rect=(1920,0,3840,1080)
        work=(1920,0,3840,1040)
        self.assertEqual(typeset_bounds(rect,work,2),(1944,24,1872,992))
        self.assertEqual(typeset_bounds((-1920,-80,0,1080),(-1920,0,0,1040),1),(-1908,12,1896,1016))

    def test_document_geometry_never_accepts_invalid_coordinates_or_colors(self):
        frame={'box':[.25,-.1,.9,.4],'wrap':True,'em':.03,'color':[0,0,255]}
        self.assertTrue(valid_text_frame(frame))
        self.assertFalse(valid_text_frame({**frame,'em':float('inf')}))
        self.assertFalse(valid_text_frame({**frame,'box':[.9,0,.25,1]}))
        self.assertFalse(valid_text_frame({**frame,'color':[255,0,-1]}))

    def test_document_view_from_gradient_extracts_rotation_invariant_scale(self):
        # 200% DPI at 100% PS zoom -> matrix [2, 0, 0, 2, ...] -> matrix_scale 0.5
        view=document_view_from_gradient({'matrix':[2,0,0,2,-525,-614],'viewport':[0,0,1920,1080],'document':[800,600]})
        self.assertAlmostEqual(view['matrix_scale'],0.5,places=6)
        self.assertEqual(view['viewport'],[0,0,1920,1080])
        self.assertEqual(view['document'],[800,600])
        # 90-degree rotated 200% zoom -> det = 0.25 -> matrix_scale = 2.0
        rotated=document_view_from_gradient({'matrix':[0,.5,-.5,0,-75,60],'viewport':[-960,30,0,900],'document':[200,100]})
        self.assertAlmostEqual(rotated['matrix_scale'],2.0,places=6)
        for bad in ({'matrix':[1,2,1,2,0,0],'viewport':[0,0,100,100],'document':[100,100]},
                    {'matrix':[10000,0,0,10000,0,0],'viewport':[0,0,100,100],'document':[100,100]}):
            with self.assertRaises(ValueError):
                document_view_from_gradient(bad)


class GeneratorPixelFormatTests(unittest.IsolatedAsyncioTestCase):
    async def test_unrelated_wakeup_cannot_supply_a_canvas_receipt(self):
        with TemporaryDirectory() as runtime:
            folder=Path(runtime)/'text-canvas'
            folder.mkdir()
            ready={'version':4,'session':'test','token':'a'*32}
            def signal(timeout):
                identity=next(folder.glob('read-*.json')).stem[5:]
                if watcher.wait.call_count==1:
                    (folder/'other.json').write_text('{}')
                else:
                    (folder/(identity+'.json')).write_text(json.dumps({'id':identity,'session':'old'}))
                return True
            with patch('backend.text_canvas.connection',return_value=ready), \
                 patch('backend.text_canvas.PluginDataWatcher') as factory:
                watcher=factory.return_value.__enter__.return_value
                watcher.wait.side_effect=signal
                with self.assertRaisesRegex(RuntimeError,'画布回执身份不符'):
                    await read_canvas(runtime,51,{'document_id':7,'active_layer_id':9},background=True)
                self.assertEqual(watcher.wait.call_count,2)
                factory.return_value.__exit__.assert_called_once()

    async def test_generator_only_reads_the_negotiated_pixel_file(self):
        target={'document_id':7,'active_layer_id':9}
        raw=b'\x13\x2a\x17\xcf'
        cases=((3,{},'.rgba',False), (4,{},'.rgba',False), (4,{'pixel_format':'bgra'},'.bgra',False),
               (3,{'pixel_format':'bgra'},'.bgra',True), (4,{'pixel_format':'argb'},'.rgba',True),
               (4,{'pixel_format':None},'.rgba',True), (4,{'pixel_format':['bgra']},'.bgra',True))
        for version, fields, suffix, rejected in cases:
            with self.subTest(version=version,fields=fields), TemporaryDirectory() as runtime:
                folder=Path(runtime)/'text-canvas'
                folder.mkdir()
                ready={'version':version,'session':'test','token':'a'*32}

                def produce(path, request):
                    self.assertEqual(request.get('pixel_format'),'bgra' if version==4 else None)
                    self.assertEqual((request['doc'],request['layer']),(7,9))
                    path.write_text(json.dumps(request),'utf-8')
                    identity=request['id']
                    (folder/(identity+suffix)).write_bytes(raw)
                    reply={'id':identity,'session':'test','doc':7,'layer':9,'width':1,'height':1,
                           'history':34,'background':True,**fields}
                    (folder/(identity+'.json')).write_text(json.dumps(reply),'utf-8')

                with patch('backend.text_canvas.connection',return_value=ready), \
                     patch('backend.text_canvas.atomic_json',side_effect=produce):
                    if rejected:
                        with self.assertRaisesRegex(RuntimeError,'画布像素格式无效'):
                            await read_canvas(runtime,51,target,background=True)
                    else:
                        memory,result=await read_canvas(runtime,51,target,background=True)
                        try:
                            self.assertEqual(memory[:],raw)
                            self.assertEqual(result.get('pixel_format'),fields.get('pixel_format'))
                        finally:
                            memory.close()
                self.assertFalse(list(folder.iterdir()))


class MenuToolsTests(unittest.IsolatedAsyncioTestCase):
    async def test_font_refresh_retries_when_idle_and_releases_busy_session(self):
        rows=[['Arial','Regular','ArialMT']]
        call=Mock(return_value={'session':'s','fonts':rows})
        self.app.bridge=SimpleNamespace(transport=SimpleNamespace(call=call))
        self.tools.pending=True
        with patch('backend.menu_tools.asyncio.sleep',new_callable=AsyncMock):
            await self.tools._schedule_font_catalog_refresh('s')
            call.assert_not_called()
            self.assertIsNone(self.tools._font_refresh_session)
            self.tools.pending=False
            await self.tools._schedule_font_catalog_refresh('other')
            self.assertIsNone(self.tools._font_catalog_cache)
            await self.tools._schedule_font_catalog_refresh('s')
            self.assertEqual(self.tools._font_catalog_cache,('s',rows))
            self.assertEqual(call.call_count,2)

    async def test_wrapped_table_layout_uses_read_only_menu_route(self):
        reply={'layout_id':'stamp','revision':'r','layout':{'schema':1}}
        self.tools.table_only=True
        self.tools.text.table_layout=AsyncMock(return_value=reply)
        self.tools.text.table=AsyncMock(side_effect=AssertionError('unexpected write'))
        request={'revision':'r','cells':[['A']]}
        result=await self.tools.request(self.request('text.table.layout',args=request))
        self.assertEqual(result,reply)
        self.tools.text.table_layout.assert_awaited_once_with(request)
        self.tools.text.table.assert_not_called()
        self.assertEqual(self.app.desktop.require_menu_tools.call_count,2)
        self.assertEqual(self.app.desktop.event.call_args.args[0]['result'],reply)

    async def test_saved_table_reads_background_without_its_selected_layer(self):
        self.app.runtime='test';self.app.desktop.target=1
        self.app.bridge=Mock()
        target={'session':'s','document_id':1,'active_layer_id':2,'layer_ids':[2]}
        self.tools.text.snapshot={'target':target,'table':[['a']],'revision':'r','canvas_history':34}
        memory=Mock()
        read=AsyncMock(return_value=(memory,{'history':34,'background':True}))
        with patch('backend.menu_tools.text_canvas.read',new=read):
            self.assertEqual(await self.tools.request(self.request('text.canvas',args={'revision':'r','background':True})),
                             {'history':34,'background':True,'revision':'r'})
        self.assertEqual(read.await_args.args[2],target)
        self.assertIs(read.await_args.kwargs['background'],True)

    async def test_missing_generator_uses_reference_and_preserves_revision(self):
        self.app.runtime='test';self.app.desktop.target=1;self.app.bridge=Mock()
        saved={'target':{},'revision':'r','canvas_history':34,'canvas_reference_available':True}
        self.tools.text.snapshot=saved
        with patch('backend.menu_tools.text_canvas.read',new=AsyncMock(side_effect=CanvasUnavailable('offline',state='limited'))), \
             patch('backend.menu_tools.text_canvas.read_reference',return_value=(Mock(),{'history':34,'reference':True})) as reference:
            result=await self.tools.request(self.request('text.canvas',args={'revision':'r','background':True}))
            self.assertEqual(result,{'history':34,'reference':True,'revision':'r'})
            reference.assert_called_once_with(self.app.bridge,saved,dimension=False,exclude_group_id=0)
        self.assertIs(self.tools.text.snapshot,saved)

    async def test_standalone_table_reference_fallback_to_generator_and_stale_guard(self):
        self.app.runtime='test';self.app.desktop.target=1;self.app.bridge=Mock()
        target={'session':'s','document_id':1,'active_layer_id':2,'layer_ids':[2]}
        saved={'target':target,'table_only':True,'revision':'r','canvas_history':34,'canvas_reference_available':True}
        self.tools.table_only=True
        self.tools.text.snapshot=saved
        memory=Mock()
        read=AsyncMock(return_value=(memory,{'history':34,'background':False,'pixel_format':'bgra'}))
        with patch('backend.menu_tools.text_canvas.connection',return_value={'version':4}), \
             patch('backend.menu_tools.text_canvas.read_reference',side_effect=CanvasUnavailable('modal busy',state='limited')), \
             patch('backend.menu_tools.text_canvas.read',new=read):
            result=await self.tools.request(self.request('text.canvas',args={'revision':'r','background':False}))
            self.assertEqual(result,{'history':34,'background':False,'pixel_format':'bgra','reference':True,'revision':'r'})
        read.assert_awaited_once()
        # A stale target must never silently fall back to Generator.
        read.reset_mock()
        with patch('backend.menu_tools.text_canvas.connection',return_value={'version':4}), \
             patch('backend.menu_tools.text_canvas.read_reference',side_effect=CanvasTargetChanged()), \
             patch('backend.menu_tools.text_canvas.read',new=read):
            result=await self.tools.request(self.request('text.canvas',request=2,args={'revision':'r','background':False}))
            self.assertIn('error',result)
            self.assertEqual(self.app.desktop.event.call_args.args[0]['canvas_state'],'stale')
            read.assert_not_awaited()

    async def test_canvas_history_uses_existing_revision_and_rejects_an_edit(self):
        self.app.runtime='test';self.app.desktop.target=1
        self.tools.text.snapshot={'target':{},'text':'before','revision':'first','canvas_history':34}
        call=Mock()
        self.app.bridge=SimpleNamespace(transport=SimpleNamespace(call=call))
        memory=Mock()
        frame={'history':34}
        plan=self.tools.text.plan=object()
        with patch('backend.menu_tools.text_canvas.read',new=AsyncMock(return_value=(memory,frame))):
            accepted=await self.tools.request(self.request('text.canvas',args={'revision':'first'}))
            self.assertEqual(accepted['revision'],'first')
            self.assertIs(self.tools.text.plan,plan)
            frame['history']=35
            refused=await self.tools.request(self.request('text.canvas',request=2,args={'revision':'first'}))
            self.assertIn('error',refused)
            self.assertEqual(self.app.desktop.event.call_args.args[0]['canvas_state'],'stale')
            self.assertIsNone(self.tools.text.snapshot)
            self.assertIsNone(self.tools.text.plan)
        call.assert_not_called()
        memory.close.assert_called_once()

    async def test_typeset_can_open_without_generator(self):
        self.app.runtime=Path('test')
        with patch('backend.menu_tools.text_canvas.connection',return_value=None), \
             patch('backend.menu_tools.typeset_settings.load',return_value={}), \
             patch('backend.menu_tools.typeset_settings.load_styles',return_value={}):
            result=await self.tools.open({'menu_epoch':6,'params':{'mode':'typeset'}})
        self.assertEqual(result['epoch'],7)
        self.assertEqual(self.app.desktop.event.call_args.args[0]['mode'],'typeset')

    async def test_failed_background_retries_without_rereading_draft_and_old_epoch_is_rejected(self):
        self.app.runtime=Path('test')
        self.app.desktop.target=1
        self.app.bridge=Mock()
        saved=self.tools.text.snapshot={'target':{},'revision':'r','canvas_history':34}
        plan=self.tools.text.plan=object()
        memory=Mock()
        read=AsyncMock(side_effect=[CanvasUnavailable('background missing'),(memory,{'history':34})])
        with patch('backend.menu_tools.text_canvas.read',new=read):
            result=await self.tools.request(self.request('text.canvas',args={'revision':'r'}))
            self.assertIn('error',result)
            self.assertEqual(self.app.desktop.event.call_args.args[0]['canvas_state'],'failed')
            self.assertIs(self.tools.text.snapshot,saved)
            self.assertIs(self.tools.text.plan,plan)
            result=await self.tools.request(self.request('text.canvas',request=2,args={'revision':'r'}))
            self.assertEqual(result['revision'],'r')
            self.assertIs(self.tools.text.plan,plan)
            self.tools.epoch=8
            self.tools.last_request=0
            result=await self.tools.request(self.request('text.canvas',request=3,args={'revision':'r'}))
            self.assertIn('error',result)
            self.assertEqual(read.await_count,2)

    async def test_original_canvas_rebinds_revision_only_for_unchanged_text(self):
        target={'session':'s','document_id':1,'active_layer_id':2,'layer_ids':[2]}
        self.tools.epoch=7
        self.app.runtime='test';self.app.desktop.target=1
        saved={'target':target,'text':'before','revision':'first','style_source':{}}
        self.tools.text.snapshot=saved
        fresh={**saved,'revision':'second'}
        self.app.bridge=SimpleNamespace(transport=SimpleNamespace(call=Mock(return_value={'text':fresh})))
        memory=Mock()
        with patch('backend.menu_tools.text_canvas.read',new=AsyncMock(return_value=(memory,{}))):
            def request(i,revision):
                return self.tools.request({'menu_epoch':7,'params':{'request':i,'action':'text.canvas','args':{'revision':revision}}})
            self.assertEqual((await request(1,'first'))['revision'],'second')
            fresh['text']='external edit'
            self.assertIn('error',await request(2,'second'))
            memory.close.assert_called_once()

    def setUp(self):
        self.app=SimpleNamespace(panel_lock=asyncio.Lock(),desktop=SimpleNamespace(
            require_menu_tools=Mock(),open_menu_tools=Mock(return_value=7),event=Mock(),
            menu_layer_context={'session':'s','document_id':1,'layer_ids':[2]},resize_menu_tools=Mock()),broadcast=AsyncMock())
        self.tools=MenuTools(self.app);self.tools.epoch=7
        self.available=patch('backend.menu_tools.require_available');self.available.start();self.addCleanup(self.available.stop)

    def request(self,action='layers.search',request=1,epoch=7,args=None):
        return {'menu_epoch':epoch,'params':{'request':request,'action':action,'args':args or {}}}

    async def test_dimension_fonts_require_current_revision_and_session(self):
        self.tools.dimension_only=True
        self.tools.dimension.snapshot={'revision':'dim1','target':{'session':'s'}}
        rows=[['Arial','Regular','ArialMT']]
        call=Mock(return_value={'session':'old','fonts':rows})
        self.app.bridge=SimpleNamespace(transport=SimpleNamespace(call=call))
        self.tools._cache_fonts=AsyncMock()
        def request(n, revision='dim1'):
            return self.tools.request(self.request('text.fonts',request=n,args={'revision':revision}))
        self.assertIn('error',await request(1,'old'))
        call.assert_not_called()
        self.assertIn('error',await request(2))
        self.tools._cache_fonts.assert_not_awaited()
        call.return_value={'session':'s','fonts':rows}
        self.assertEqual((await request(3))['fonts'],rows)
        self.tools._cache_fonts.assert_awaited_once_with('s',rows)

    async def test_dimension_read_does_not_wait_for_a_gradient_view(self):
        target={'session':'s','document_id':1,'active_layer_id':2,'layer_ids':[2]}
        read=Mock(return_value={'dimension':{'target':target,'revision':'d','document':[1024,512,72],
                                            'canvas_history':5,'canvas_reference_available':True}})
        self.app.bridge=SimpleNamespace(transport=SimpleNamespace(call=read))
        self.tools.dimension_only=True
        self.tools._read_document_view=AsyncMock(side_effect=AssertionError('unused gradient view'))
        result=await self.tools.request(self.request('dimension.read'))
        self.assertTrue(result['canvas_available'])
        read.assert_called_once_with('inspect',dimension_inspect=True,timeout=20)
        self.tools._read_document_view.assert_not_awaited()

    async def test_dimension_thumbnail_requires_new_proof_and_an_independent_mapping(self):
        self.tools.dimension_only=True
        self.app.bridge=Mock()
        saved={'revision':'d','target':{'session':'s','document_id':1,'active_layer_id':2,'layer_ids':[2]},
               'document':[2,1,72],'canvas_history':5,'canvas_reference_available':True,'existing_group_ids':{4}}
        frame={'document_id':1,'layer_id':2,'history':5,'width':2,'height':1,
               'source_width':2,'source_height':1,'encoding':'rgb'}
        first='a'*32
        with TemporaryDirectory() as folder:
            self.app.bridge.transport.folder=folder
            (Path(folder)/('text-canvas-'+first+'.rgb')).write_bytes(b'abcdef')
            for seq,case in enumerate(('original','hit','wrong','group','history','table','text','changed_size'),1):
                self.tools.dimension.snapshot=dict(saved,revision=str(seq))
                if case=='history':self.tools.dimension.snapshot['canvas_history']=6
                if case in ('table','text','changed_size'):
                    self.tools.dimension_only=False
                    self.tools.text.snapshot=dict(saved,revision=str(seq),table_only=case=='table',
                                                  canvas_document=[3 if case=='changed_size' else 2,1,72])
                key='abcdef01'[seq-1]*32
                reply=dict(frame,frame_id=key)
                if seq==1:reply['reusable']=True
                else:reply['reuse_frame_id']='x'*32 if case=='wrong' else first
                call=self.app.bridge.transport.call
                call.return_value={'id':key,'session':'s','result':reply}
                args={'revision':str(seq),'background':False}
                if case=='group':args['exclude_group_id']=4
                await self.tools.request(self.request('text.canvas',seq,args=args))
                event=self.app.desktop.event.call_args.args[0]
                self.assertEqual(event['ok'],case in ('original','hit','table','text'),(case,event.get('error')))
                field='dimension_canvas' if self.tools.dimension_only else 'text_canvas'
                self.assertEqual('reuse_frame_id' in call.call_args.kwargs[field],case in ('hit','wrong','table','text'))
                if event['ok']:
                    self.assertEqual(event['result']['mapping'],key)
                    self.assertNotIn('_reusable',event['result'])
                    self.assertEqual(self.tools._canvas_frame.pixels,b'abc\xffdef\xff')
                    self.assertEqual(self.tools._canvas_frame.identity,first)
            self.assertEqual(call.call_count,8)

    async def test_arrangement_menu_owns_the_preview_and_rechecks_before_write(self):
        from tests.test_arrangement import source
        target={'session':'s','document_id':2,'active_layer_id':11,'layer_ids':[11]}
        observed=dict(target=target,revision='s-arr-1',layers=[source(11)])
        read=Mock(return_value=dict(session='s',arrangement=observed))
        async def write(current,payload,before_dispatch):
            self.assertEqual(current,target)
            self.assertEqual([item['x'] for item in payload['items']],[5,10])
            await before_dispatch(current)
            return {'task_id':'t'}
        self.app.bridge=SimpleNamespace(transport=SimpleNamespace(call=read),execute_arrangement=AsyncMock(side_effect=write))
        self.assertIn('error',await self.tools.request(self.request('arrange.read')))
        await self.tools.open({'params':{'mode':'arrange'},'menu_epoch':7})
        self.assertIn('error',await self.tools.request(self.request('layers.search')))
        self.assertEqual((await self.tools.request(self.request('arrange.read',2)))['target'],target)
        args={'revision':'s-arr-1','params':dict(mode='line',step=[5,0],count=2)}
        self.assertEqual(len((await self.tools.request(self.request('arrange.plan',3,args=args)))['items']),2)
        self.assertIn('error',await self.tools.request(self.request('arrange.apply',4,epoch=6,args=args)))
        self.app.bridge.execute_arrangement.assert_not_awaited()
        result=await self.tools.request(self.request('arrange.apply',5,args=args))
        self.assertEqual(result['task_id'],'t')
        self.assertIn('error',await self.tools.request(self.request('arrange.apply',6,args=args)))
        self.app.bridge.execute_arrangement.assert_awaited_once()
        read.assert_called_once_with('inspect',arrangement_inspect=True)

    async def test_direct_write_routes_through_the_same_fresh_menu_guard(self):
        async def write(args,menu_guard):
            await menu_guard();return {'message':'written'}
        self.tools.text.write=AsyncMock(side_effect=write)
        args={'revision':'r','draft':'one\ntwo'}
        result=await self.tools.request(self.request('text.write',args=args))
        self.assertEqual(result,{'message':'written'});self.assertTrue(self.app.desktop.event.call_args.args[0]['ok'])
        self.assertEqual(self.tools.text.write.call_args.args[0],args)
        self.assertEqual(self.app.desktop.require_menu_tools.call_count,2)
        self.app.broadcast.assert_awaited_once_with({'type':'notice','scope':'operation','ok':True,'message':'written'})

    async def test_text_read_attaches_document_view_when_gradient_view_is_available(self):
        target={'session':'s','document_id':1,'active_layer_id':2,'layer_ids':[2]}
        self.tools.text.read=AsyncMock(return_value={'target':target,'revision':'r','name':'标题','text':'hello'})
        heartbeat={'session':'s','photoshop_version':'24.0.1','probe_version':'0.3.212'}
        raw_view={'matrix':[2,0,0,2,-100,-80],'viewport':[0,0,1920,1080],'document':[1200,800],'layer':None}
        call=Mock(return_value={'session':'s','gradient_view':raw_view})
        self.app.bridge=SimpleNamespace(transport=SimpleNamespace(observe=Mock(return_value=(True,heartbeat)),call=call))
        result=await self.tools.request(self.request('text.read'))
        call.assert_called_once_with('inspect',gradient_view_target=target)
        self.assertAlmostEqual(result['document_view']['matrix_scale'],0.5,places=6)
        self.assertEqual(result['document_view']['viewport'],[0,0,1920,1080])

    async def test_text_read_ignores_document_view_errors_without_failing(self):
        target={'session':'s','document_id':1,'active_layer_id':2,'layer_ids':[2]}
        self.tools.text.read=AsyncMock(return_value={'target':target,'revision':'r','name':'标题','text':'hello'})
        heartbeat={'session':'s','photoshop_version':'24.0.1','probe_version':'0.3.212'}
        call=Mock(side_effect=RuntimeError('transient view error'))
        self.app.bridge=SimpleNamespace(transport=SimpleNamespace(observe=Mock(return_value=(True,heartbeat)),call=call))
        result=await self.tools.request(self.request('text.read'))
        self.assertNotIn('document_view',result)
        self.assertEqual(result['revision'],'r')

    async def test_original_text_writeback_closes_without_reloading_editor(self):
        desktop=self.app.desktop
        desktop.visible=True;desktop.menu_epoch=7
        desktop.menu_layer_context={'session':'s','document_id':1,'layer_ids':[2],'kind':'text'}
        desktop.layer_context={**desktop.menu_layer_context,'plugin_time_ms':int(time.time()*1000)}
        self.tools.text.apply=AsyncMock(return_value={'message':'OK','result':json.dumps({'verified':True,'count':1})})
        result=await self.tools.request(self.request('text.apply'))
        self.assertFalse(result.get('continue_editing',False))

    async def test_table_follows_only_the_verified_new_layer_in_the_same_document(self):
        desktop=self.app.desktop
        desktop.visible=True;desktop.menu_epoch=7
        desktop.layer_context={**desktop.menu_layer_context,'layer_ids':[3],'plugin_time_ms':int(time.time()*1000)}
        self.tools.text.table=AsyncMock(return_value={'message':'OK','result':'{"verified":true,"layer_id":3}'})
        result=await self.tools.request(self.request('text.table'))
        self.assertTrue(result['continue_editing'])
        self.assertEqual(desktop.menu_layer_context['layer_ids'],[3])
        desktop.layer_context={**desktop.layer_context,'document_id':2}
        result=await self.tools.request(self.request('text.table',request=2))
        self.assertFalse(result['continue_editing'])
        self.assertEqual(desktop.menu_layer_context['document_id'],1)

    async def test_new_text_preferences_only_follow_verified_new_writes(self):
        from backend import typeset_settings
        desktop=self.app.desktop
        desktop.visible=True;desktop.menu_epoch=7
        desktop.layer_context={**desktop.menu_layer_context,'layer_ids':[3],'plugin_time_ms':int(time.time()*1000)}
        style={'font':'Example-Bold','size':18.25}
        with TemporaryDirectory() as folder:
            self.app.runtime=Path(folder)
            path=self.app.runtime/'typeset-view.json'
            typeset_settings.save(path,{**typeset_settings.DEFAULTS,'zoom':3})
            for request,(new,verified,engine) in enumerate(((False,True,'native-pdf-vector'),
                    (True,False,'native-pdf-vector'),(True,True,'unused'),(True,True,'native-pdf-vector')),1):
                self.tools.table_target=dict(desktop.menu_layer_context)
                self.tools.new_text=new
                self.tools.text.vector=AsyncMock(return_value={'message':'OK','result':json.dumps({
                    'engine':engine,'verified':verified,'layer_id':3,'new_text_style':style})})
                await self.tools.request(self.request('text.vector',request=request))
                stored=typeset_settings.load(path)
                self.assertEqual(stored.get('new_text_style'),style if request==4 else None)
                self.assertEqual(stored['zoom'],3)

    async def test_verified_plain_creation_remembers_font_and_follows_the_new_layer(self):
        from backend import typeset_settings

        desktop=self.app.desktop
        desktop.visible=True;desktop.menu_epoch=7
        desktop.layer_context={**desktop.menu_layer_context,'layer_ids':[3],'plugin_time_ms':int(time.time()*1000)}
        self.tools.table_target=dict(desktop.menu_layer_context)
        self.tools.new_text=True
        style={'font':'Example-Regular','family':'Example','size':17}
        self.tools.text.apply=AsyncMock(return_value={'message':'OK','result':json.dumps({
            'engine':'native-text-layer','verified':True,'layer_id':3,'new_text_style':style})})
        with TemporaryDirectory() as folder:
            self.app.runtime=Path(folder)
            result=await self.tools.request(self.request('text.apply'))
            self.assertTrue(result['continue_editing'])
            self.assertFalse(self.tools.new_text)
            self.assertEqual(desktop.menu_layer_context['layer_ids'],[3])
            self.assertEqual(typeset_settings.load(self.app.runtime/'typeset-view.json')['new_text_style'],style)

    async def test_split_closes_without_reloading_standalone_editor(self):
        desktop=self.app.desktop
        original={**desktop.menu_layer_context,'kind':'text'}
        desktop.visible=True
        desktop.menu_epoch=7
        for request,(ids,selected) in enumerate((
                ([5,6],5),([5,6],6),([5,5],5)),1):
            desktop.menu_layer_context=dict(original)
            desktop.layer_context={**original,'layer_ids':[selected],'plugin_time_ms':int(time.time()*1000)}
            self.tools.text.apply=AsyncMock(return_value={'message':'OK','result':json.dumps({
                'verified':True,'count':2,'layer_ids':ids})})
            result=await self.tools.request(self.request('text.apply',request=request))
            self.assertFalse(result.get('continue_editing',False))
            self.assertEqual(desktop.menu_layer_context['layer_ids'],original['layer_ids'])

    async def test_smart_split_and_existing_vector_writeback_close_without_reloading(self):
        desktop=self.app.desktop
        original={**desktop.menu_layer_context,'kind':'smart','plugin_time_ms':int(time.time()*1000)}
        desktop.visible=True
        desktop.menu_epoch=7
        desktop.menu_layer_context=desktop.layer_context=original
        self.tools.new_text=False
        self.tools.text.apply=AsyncMock(return_value={'message':'OK','result':json.dumps({
            'verified':True,'count':2,'layer_ids':[5,6],'layer_id':5,'engine':'native-pdf-vector'})})
        result=await self.tools.request(self.request('text.apply'))
        self.assertFalse(result.get('continue_editing',False))
        self.tools.text.apply.assert_awaited_once()
        # Existing smart text object single-layer writeback also closes without reloading
        self.tools.text.vector=AsyncMock(return_value={'message':'OK','result':json.dumps({
            'verified':True,'count':1,'layer_id':5,'engine':'native-pdf-vector'})})
        result2=await self.tools.request(self.request('text.vector',request=2))
        self.assertFalse(result2.get('continue_editing',False))

    async def test_open_is_epoch_bound_and_never_queues(self):
        await self.tools.open({'menu_epoch':6,'params':{'mode':'split'}})
        self.app.desktop.open_menu_tools.assert_called_once_with('split',6)
        self.app.desktop.event.assert_called_once_with({'type':'menu.tools.opened','epoch':7,'mode':'split'})
        await self.app.panel_lock.acquire()
        with self.assertRaisesRegex(RuntimeError,'未接受'):await self.tools.open({})
        self.app.panel_lock.release()
        self.assertEqual(self.app.desktop.open_menu_tools.call_count,1)

    async def test_stale_menu_and_duplicate_requests_never_call_host(self):
        self.tools.search.search=AsyncMock(return_value={'message':'done','items':[]})
        await self.tools.request(self.request(epoch=6))
        self.tools.search.search.assert_not_called()
        await self.tools.request(self.request())
        await self.tools.request(self.request())
        self.tools.search.search.assert_awaited_once()
        self.assertFalse(self.tools.pending)
        self.assertFalse(self.app.desktop.event.call_args.args[0]['ok'])

    async def test_closed_menu_is_checked_before_reads(self):
        self.app.desktop.require_menu_tools.side_effect=RuntimeError('closed')
        self.tools.search.search=AsyncMock()
        await self.tools.request(self.request())
        self.tools.search.search.assert_not_called()
        self.assertIn('closed',self.app.desktop.event.call_args.args[0]['error'])

    async def test_changed_text_target_invalidates_snapshot(self):
        self.tools.text.read=AsyncMock(return_value={'target':{'session':'s','document_id':1,'layer_ids':[999]}})
        self.tools.text.snapshot={'revision':'old'}
        await self.tools.request(self.request('text.read'))
        self.assertIsNone(self.tools.text.snapshot)
        self.assertIn('目标已改变',self.app.desktop.event.call_args.args[0]['error'])

    async def test_preview_does_not_take_the_write_slot_and_drops_old_epoch(self):
        entered=asyncio.Event();release=asyncio.Event()
        async def read(args,menu_guard=None):entered.set();await release.wait();return {'available':False,'reason':'empty'}
        self.tools.search.preview=AsyncMock(side_effect=read)
        args={'menu_epoch':7,'params':{'request':1,'search_id':'q','index':0}}
        task=asyncio.create_task(self.tools.preview(args));await entered.wait()
        self.assertFalse(self.tools.pending)
        await self.tools.preview(args)
        self.assertEqual(self.tools.search.preview.await_count,1)
        self.assertEqual(self.tools.preview_request,(7,1))
        self.app.desktop.event.assert_not_called()
        self.tools.epoch=8;self.app.desktop.event.reset_mock();release.set();await task
        self.app.desktop.event.assert_not_called();self.assertIsNone(self.tools.preview_request)

    async def test_preview_checks_closed_and_busy_menu_before_host(self):
        self.tools.search.preview=AsyncMock()
        args={'menu_epoch':7,'params':{'request':1,'search_id':'q','index':0}}
        self.tools.pending=True;await self.tools.preview(args)
        self.tools.search.preview.assert_not_called();self.tools.pending=False
        self.app.desktop.require_menu_tools.side_effect=RuntimeError('closed');await self.tools.preview(args)
        self.tools.search.preview.assert_not_called()

    async def test_write_rechecks_menu_after_durable_capture(self):
        async def split(args,menu_guard):
            self.tools.epoch=8
            await menu_guard({'document_id':1,'layer_ids':[2]})
        self.tools.text.split=AsyncMock(side_effect=split)
        await self.tools.request(self.request('text.split'))
        self.assertFalse(self.app.desktop.event.call_args.args[0]['ok'])
        self.assertIn('工具会话已改变',self.app.desktop.event.call_args.args[0]['error'])
        self.assertFalse(self.app.broadcast.call_args.args[0]['ok'])

    async def test_executor_target_argument_reaches_menu_guard(self):
        async def focus(args,menu_guard):
            await menu_guard({'document_id':1,'layer_ids':[2]})
            return {'message':'done'}
        self.tools.search.focus=AsyncMock(side_effect=focus)
        result=await self.tools.request(self.request('layers.focus'))
        self.assertEqual(result,{'message':'done'})
        self.assertTrue(self.app.desktop.event.call_args.args[0]['ok'])
        self.app.desktop.require_menu_tools.assert_called_with(7)

    async def test_double_click_opens_verified_search_object_in_new_editor_epoch(self):
        self.app.runtime=Path('test')
        target={'session':'s','document_id':2,'layer_ids':[3]}
        self.app.desktop.layer_context={**target,'kind':'smart','locked':False,'plugin_time_ms':time.time()*1000}
        self.app.desktop.open_menu_tools.return_value=8
        self.tools.search.destination=Mock(return_value=({'session':'s'},{
            'document_id':2,'layer_id':3,'type':'smart-object','text_source':True}))
        self.tools.search.focus=AsyncMock()
        self.tools.text.read=AsyncMock(return_value={'target':target,'vector_object':True})
        with patch('backend.menu_tools.typeset_settings.load',return_value={}),patch('backend.menu_tools.typeset_settings.load_styles',return_value={}):
            result=await self.tools.request(self.request('layers.edit-text',args={'search_id':'id','index':0}))
        self.assertEqual(result['epoch'],8)
        self.assertEqual(self.app.desktop.open_menu_tools.call_args.args,('typeset',7))
        self.assertTrue(self.app.desktop.open_menu_tools.call_args.kwargs['selected_text']['text_source'])
        self.assertEqual(self.app.desktop.event.call_args.args[0]['mode'],'typeset')

    async def test_search_edit_rechecks_target_when_focus_receipt_precedes_context(self):
        self.app.runtime=Path('test')
        target={'session':'s','document_id':2,'layer_ids':[3]}
        context={**target,'schema':1,'kind':'text','mask':15,'locked':False,'plugin_time_ms':time.time()*1000}
        self.app.desktop.layer_context={**context,'layer_ids':[9]}
        self.app.desktop.open_menu_tools.return_value=8
        self.app.bridge=Mock()
        self.app.bridge.transport.call.return_value={'layer_context':context}
        self.tools.search.destination=Mock(return_value=({'session':'s'},{'document_id':2,'layer_id':3,'type':'text'}))
        self.tools.search.focus=AsyncMock()
        with patch('backend.menu_tools.typeset_settings.load',return_value={}),patch('backend.menu_tools.typeset_settings.load_styles',return_value={}):
            opened=await self.tools.request(self.request('layers.edit-text'))
        self.assertEqual(opened['epoch'],8)
        self.assertEqual(self.app.desktop.layer_context['layer_ids'],[3])
        self.app.bridge.transport.call.assert_called_once_with('inspect',expected_session='s',layer_selection=True)

    async def test_double_click_does_not_open_stale_or_unverified_search_target(self):
        expected={'document_id':2,'layer_id':3,'type':'smart-object','text_source':True}
        self.app.desktop.layer_context={'session':'s','document_id':2,'layer_ids':[9],
            'kind':'smart','locked':False,'plugin_time_ms':time.time()*1000}
        self.tools.search.destination=Mock(return_value=({'session':'s'},expected))
        self.tools.search.focus=AsyncMock()
        self.app.bridge=Mock()
        self.app.bridge.transport.call.return_value={
            'layer_context':{**self.app.desktop.layer_context,'schema':1,'mask':15}}
        result=await self.tools.request(self.request('layers.edit-text'))
        self.assertIn('error',result)
        self.app.desktop.open_menu_tools.assert_not_called()

    async def test_native_thumbnail_uses_the_prevalidated_target_after_fresh_text_read(self):
        target={'session':'s','document_id':2,'layer_ids':[3]}
        context={**target,'text_source':True}
        self.app.desktop.require_text_thumbnail=Mock(return_value=context)
        self.tools._open=AsyncMock(return_value={'epoch':8})
        event={'identity':1}
        reader=AsyncMock(return_value={'target':target,'vector_object':True})
        source=SimpleNamespace(read=reader)
        with patch('backend.menu_tools.TextTools',return_value=source):
            self.assertEqual(await self.tools.open_text_thumbnail(event),{'epoch':8})
        reader.assert_awaited_once_with({},fast=True)
        self.tools._open.assert_awaited_once_with('typeset',None,selected_text=context,
                                                 thumbnail_read=(source,reader.return_value))
        self.assertEqual(self.app.desktop.require_text_thumbnail.call_count,2)

    async def test_native_thumbnail_drops_a_selection_that_changes_during_read(self):
        expected={'session':'s','document_id':2,'layer_ids':[3]}
        changed={**expected,'layer_ids':[4]}
        self.app.desktop.require_text_thumbnail=Mock(side_effect=[expected,changed])
        self.tools._open=AsyncMock()
        reader=AsyncMock(return_value={'target':expected,'vector_object':True})
        with patch('backend.menu_tools.TextTools',return_value=SimpleNamespace(read=reader)):
            self.assertIsNone(await self.tools.open_text_thumbnail({'identity':1}))
        self.tools._open.assert_not_called()
        self.assertFalse(self.tools.pending)

    async def test_pending_request_is_rejected_without_queue(self):
        self.tools.pending=True;self.tools.search.search=AsyncMock()
        await self.tools.request(self.request())
        self.tools.search.search.assert_not_called()
        self.assertTrue(self.tools.pending)
        self.tools.pending=False;self.tools.preview_request=(7,9)
        await self.tools.request(self.request())
        self.tools.search.search.assert_not_called()
        self.assertEqual(self.tools.preview_request,(7,9))

    async def test_duplicate_in_flight_cannot_finish_the_original_ui_request(self):
        self.tools.pending=True;self.tools.last_request=1
        await self.tools.request(self.request())
        self.app.desktop.event.assert_not_called();self.assertTrue(self.tools.pending)

    async def test_split_and_focus_keep_native_feedback_and_forward_guard(self):
        app=SimpleNamespace(operation_lock=asyncio.Lock(),desktop=SimpleNamespace(focus_search_result=Mock()),
            bridge=SimpleNamespace(execute_text=AsyncMock(return_value={'message':'done'}),execute_focus=AsyncMock(return_value={'message':'done'}),busy=False,layer_context={}),broadcast=AsyncMock())
        guard=AsyncMock()
        text=TextTools(app);text.available=Mock();target={'session':'s','document_id':1,'active_layer_id':2,'layer_ids':[2]}
        text.snapshot={'revision':'r','target':target};params={'revision':'r','breaks':[2,3]}
        await text.split(params,menu_guard=guard)
        app.desktop.focus_search_result.assert_called_once_with(keep_menu=True)
        app.bridge.execute_text.assert_awaited_once_with(target,params,'text.split',before_dispatch=guard)
        app.desktop.focus_search_result.reset_mock()
        search=LayerSearch(app);search.available=Mock();search.valid_until=float('inf');row={'layer_id':3}
        search.result={'search_id':'x','session':'s','items':[row]}
        await search.focus({'search_id':'x','index':0},menu_guard=guard)
        app.desktop.focus_search_result.assert_called_once_with(keep_menu=True)
        app.bridge.execute_focus.assert_awaited_once_with('s',row,before_dispatch=guard)


class MenuToolsDesktopTests(unittest.TestCase):
    def test_preview_result_reaches_native_transport_intact(self):
        desktop=Desktop('http://localhost',Mock());stream=io.StringIO()
        desktop.process=SimpleNamespace(poll=lambda:None,stdin=stream)
        for payload in ({'ok':True,'result':{'available':True,'width':1,'height':1,'pixels':[255,0,0,255]}},
                        {'ok':True,'result':{'available':False,'reason':'empty'}},
                        {'ok':False,'error':'unknown'}):
            event={'type':'menu.tools.preview.result','epoch':7,'request':9,**payload}
            desktop.event(event)
            self.assertEqual(json.loads(stream.getvalue()),event)
            stream.seek(0);stream.truncate()
        desktop.event({'type':'not-a-menu-event'})
        self.assertEqual(stream.getvalue(),'')

    def test_write_progress_reaches_native_transport_with_original_request(self):
        desktop=Desktop('http://localhost',Mock())
        stream=io.StringIO()
        desktop.process=SimpleNamespace(poll=lambda:None,stdin=stream)
        event={'type':'menu.tools.progress','epoch':7,'request':9,'action':'text.table','message':'表格已排版 3/4 行'}
        desktop.event(event)
        self.assertEqual(json.loads(stream.getvalue()),event)

    def test_native_menu_hands_focus_to_its_verified_owner(self):
        desktop=Desktop('http://localhost',Mock());desktop.hwnd=2;desktop.menu_epoch=7;desktop.visible=desktop.menu_tools_active=True
        foreground=[2];desktop.gui=Mock();desktop.gui.GetForegroundWindow.side_effect=lambda:foreground[0]
        desktop._is_photoshop=Mock(return_value=True);desktop._workspace_root=lambda h:1 if h==1 else None
        desktop._is_menu_window=lambda h:h==2
        desktop.gui.EnumWindows.side_effect=lambda callback,arg:callback(1,arg)
        desktop.gui.PostMessage.side_effect=lambda *args:foreground.__setitem__(0,1)
        desktop.gui.SendMessageTimeout.side_effect=TimeoutError("(1460, 'SendMessageTimeout')")
        desktop.require_action_focus=Mock();desktop.focus_search_result(keep_menu=True)
        args=desktop.gui.PostMessage.call_args.args
        self.assertEqual(args[:3],(2,0x8019,1));self.assertEqual(args[3]>>32,7)
        desktop.gui.SendMessageTimeout.assert_not_called()
        desktop.gui.SetForegroundWindow.assert_not_called()

    def test_delayed_focus_is_confirmed_without_resending_and_close_or_foreign_cancels(self):
        for transition in ('ready','closed','tools-closed','new-window','new-session','foreign','timeout','post-error'):
            with self.subTest(transition=transition):
                desktop=Desktop('http://localhost',Mock());desktop.hwnd=2;desktop.menu_epoch=7;desktop.visible=desktop.menu_tools_active=True
                foreground=[2];elapsed=[0.];desktop.gui=Mock();desktop.gui.GetForegroundWindow.side_effect=lambda:foreground[0]
                desktop._is_photoshop=Mock(return_value=True);desktop._workspace_root=lambda h:1 if h==1 else None;desktop._is_menu_window=lambda h:h==2
                desktop.gui.EnumWindows.side_effect=lambda callback,arg:callback(1,arg);desktop.require_action_focus=Mock()
                if transition=='post-error':desktop.gui.PostMessage.side_effect=OSError('message queue unavailable')
                def wait(seconds):
                    elapsed[0]+=.1
                    if elapsed[0]>=.3:
                        if transition=='ready':foreground[0]=1
                        elif transition=='closed':desktop.visible=False
                        elif transition=='tools-closed':desktop.menu_tools_active=False
                        elif transition=='new-window':desktop.hwnd=4
                        elif transition=='new-session':desktop.menu_epoch=8
                        elif transition=='foreign':foreground[0]=3
                with patch('backend.desktop.time.monotonic',side_effect=lambda:elapsed[0]),patch('backend.desktop.time.sleep',side_effect=wait):
                    if transition=='ready':desktop.focus_search_result(keep_menu=True)
                    else:
                        with self.assertRaisesRegex(RuntimeError,'未执行'):desktop.focus_search_result(keep_menu=True)
                desktop.gui.PostMessage.assert_called_once();desktop.gui.SendMessageTimeout.assert_not_called();desktop.gui.SetForegroundWindow.assert_not_called()
                self.assertEqual(desktop.require_action_focus.call_count,1 if transition=='ready' else 0)

    def test_foreign_foreground_is_not_activated_over_for_menu_tools(self):
        desktop=Desktop('http://localhost',Mock());desktop.hwnd=2;desktop.gui=Mock()
        desktop.gui.GetForegroundWindow.return_value=3
        desktop._is_photoshop=Mock(return_value=True);desktop._workspace_root=lambda h:1 if h==1 else None
        desktop._is_menu_window=lambda h:h==2
        desktop.gui.EnumWindows.side_effect=lambda callback,arg:callback(1,arg)
        with self.assertRaisesRegex(RuntimeError,'前台已改变'):desktop.focus_search_result(keep_menu=True)
        desktop.gui.SetForegroundWindow.assert_not_called();desktop.gui.SendMessageTimeout.assert_not_called()

    def test_open_rotates_epoch_and_waits_for_native_input_protection(self):
        desktop=Desktop('http://localhost',Mock())
        desktop.visible=True;desktop.hwnd=2;desktop.target=1;desktop.menu_epoch=6
        desktop.menu_layer_context={'kind':'text','layer_ids':[3]}
        desktop.preview_hint_anchor=[500,400];desktop.gui=Mock();desktop.gui.GetWindowRect.return_value=(0,0,1920,1080)
        desktop.gui.SendMessageTimeout.return_value=(1,1)
        desktop.icons=Mock();desktop.icons.u.GetDpiForWindow.return_value=96
        desktop.require_action_focus=Mock();desktop._native_config=Mock(return_value=9);desktop.native_applied_sequence=9
        with patch('win32api.GetCursorPos',return_value=(1100,600)),patch('win32api.GetMonitorInfo',return_value={'Work':(0,0,1920,1040)}):
            self.assertEqual(desktop.open_menu_tools('split',6),7)
        self.assertTrue(desktop.menu_tools_active);self.assertFalse(desktop.hold_active)
        self.assertEqual(desktop.text_tool_owner,1)
        self.assertEqual(desktop.gui.SendMessageTimeout.call_args_list[0].args,(2,0x800d,1,7,2,500))
        desktop.gui.SetWindowPos.assert_called_once_with(2,0,1112,260,632,780,0x4|0x10)
        self.assertTrue(all(type(v) is int for v in desktop.gui.SetWindowPos.call_args.args[2:6]))
        self.assertEqual(desktop.preview_hint_anchor,[1428,650])
        with self.assertRaisesRegex(RuntimeError,'重新打开'):desktop.require_menu_tools(6)
        desktop.gui.GetWindowRect.return_value=(-1800,100,-100,1000)
        with patch('win32api.GetCursorPos',return_value=(-1000,500)),patch('win32api.MonitorFromWindow',return_value=1),patch('win32api.GetMonitorInfo',return_value={'Work':(-1920,0,0,1040)}):
            self.assertEqual(desktop.open_menu_tools('search',7),8)
        self.assertIsNone(desktop.text_tool_owner)
        self.assertEqual(desktop.gui.SetWindowPos.call_args.args,(2,0,-988,512,432,274,0x4|0x10))
        self.assertEqual(desktop.preview_hint_anchor,[-772,649])
        with patch('win32api.GetCursorPos',return_value=(2500,2000)),patch('win32api.GetMonitorInfo',return_value={'Work':(-1920,0,0,1040)}):
            desktop.open_menu_tools('search',8)
        self.assertEqual(desktop.gui.SetWindowPos.call_args.args,(2,0,-532,726,432,274,0x4|0x10))

    def test_text_tool_passes_host_click_and_raises_above_owned_dock_without_activation(self):
        desktop=Desktop('http://localhost',Mock());desktop.gui=Mock()
        desktop.visible=True;desktop.target=desktop.text_tool_owner=1;desktop.hwnd=2
        desktop._workspace_root=lambda h:{1:1,3:1,5:5}.get(h)
        desktop.gui.GetWindowRect.return_value=(100,100,400,300)
        desktop.gui.WindowFromPoint.return_value=3
        desktop.gui.GetForegroundWindow.return_value=3
        self.assertFalse(desktop.outside_click((10,10)))
        self.assertTrue(desktop.visible)
        desktop.notify.assert_not_called()
        desktop._keep_text_tool_above_workspace()
        desktop._keep_text_tool_above_workspace()
        desktop.gui.SetWindowPos.assert_called_once_with(2,0,0,0,0,0,0x213)
        desktop.gui.SetForegroundWindow.assert_not_called()
        self.assertTrue(desktop._scope())
        desktop.gui.GetForegroundWindow.return_value=5
        self.assertFalse(desktop._scope())
        self.assertEqual(desktop.target,1)
        desktop._keep_text_tool_above_workspace()
        self.assertEqual(desktop.gui.SetWindowPos.call_count,1)

    def test_dimension_independent_input_keeps_only_the_verified_workspace(self):
        self._check_editor_workspace(True)

    def test_typeset_independent_input_keeps_only_the_verified_workspace(self):
        self._check_editor_workspace(False)

    def _check_editor_workspace(self,dimension):
        desktop=Desktop('http://localhost',Mock());desktop.gui=Mock()
        desktop.visible=desktop.menu_tools_active=desktop.typeset_open=True
        desktop.dimension_open=dimension
        desktop.target=desktop.text_tool_owner=1;desktop.hwnd=2;desktop.menu_epoch=7
        desktop.gui.GetClassName.return_value='Photoshop';desktop.gui.GetWindow.return_value=0
        desktop.gui.IsIconic.return_value=False
        desktop.gui.GetForegroundWindow.return_value=1
        desktop._workspace_root=lambda hwnd:1 if hwnd==1 else 0
        with patch('win32process.GetWindowThreadProcessId',side_effect=lambda hwnd:(hwnd,100+hwnd)):
            self.assertFalse(desktop.keep_typeset())
            desktop._editor_binding=desktop._editor_identity()
            self.assertTrue(desktop.keep_typeset())
            desktop.require_menu_tools(7)
            desktop.gui.GetWindowRect.return_value=(10,10,810,610)
            desktop.gui.WindowFromPoint.return_value=1
            desktop._keep_text_tool_above_workspace()
            self.assertEqual([c.args for c in desktop.gui.SetWindowPos.call_args_list],
                             [(2,-1,0,0,0,0,0x213),(2,-2,0,0,0,0,0x213)])
            desktop.gui.SetForegroundWindow.assert_not_called()
            desktop.gui.WindowFromPoint.return_value=2
            desktop._keep_text_tool_above_workspace()
            self.assertEqual(desktop.gui.SetWindowPos.call_count,2)
            desktop.gui.WindowFromPoint.return_value=1
            desktop._keep_text_tool_above_workspace()
            self.assertEqual(desktop.gui.SetWindowPos.call_count,4)
            desktop.gui.IsIconic.side_effect=lambda hwnd:hwnd==1
            desktop._keep_text_tool_above_workspace()
            desktop.gui.ShowWindow.assert_called_once_with(2,7)
            desktop.gui.IsIconic.side_effect=lambda hwnd:hwnd==2
            desktop._keep_text_tool_above_workspace()
            desktop.gui.ShowWindow.assert_called_with(2,4)
            desktop.gui.IsIconic.side_effect=None
            desktop.gui.GetForegroundWindow.return_value=5
            desktop._is_menu_window=lambda hwnd:hwnd==2
            with self.assertRaisesRegex(RuntimeError,'仅在 Photoshop'):desktop.require_menu_tools(7)
            desktop.gui.GetWindow.return_value=5
            self.assertFalse(desktop.keep_typeset())
            desktop.gui.GetWindow.return_value=0
            desktop.menu_epoch=8
            self.assertFalse(desktop.keep_typeset())
            desktop.menu_epoch=7
        with patch('win32process.GetWindowThreadProcessId',return_value=(1,111)):
            self.assertFalse(desktop.keep_typeset())

    @patch('win32process.GetWindowThreadProcessId',side_effect=lambda hwnd:(hwnd,100+hwnd))
    def test_typeset_retains_session_across_foreign_clicks_without_granting_host_scope(self,identity):
        desktop=Desktop('http://localhost',Mock());desktop.gui=Mock()
        desktop.visible=desktop.menu_tools_active=desktop.typeset_open=True
        desktop.target=desktop.text_tool_owner=1;desktop.hwnd=2;desktop.menu_epoch=7
        desktop.gui.GetClassName.return_value='Photoshop';desktop.gui.GetWindow.return_value=1
        desktop._editor_binding=desktop._editor_identity()
        desktop.gui.GetForegroundWindow.return_value=5
        desktop._workspace_root=lambda hwnd:1 if hwnd in (1,3) else 0
        desktop._is_menu_window=lambda hwnd:hwnd==2
        self.assertTrue(desktop.keep_typeset())
        desktop.gui.GetWindow.return_value=0
        self.assertTrue(desktop.keep_typeset())
        self.assertFalse(desktop.outside_click((10,10)))
        self.assertIn('保留',desktop.dismiss()['message'])
        desktop.gui.ShowWindow.assert_not_called();desktop.gui.SetForegroundWindow.assert_not_called()
        with self.assertRaisesRegex(RuntimeError,'仅在 Photoshop'):desktop.require_menu_tools(7)
        desktop.gui.GetForegroundWindow.return_value=3
        desktop.require_menu_tools(7)
        self.assertTrue(desktop.visible);self.assertEqual(desktop.menu_epoch,7)
        desktop.gui.GetWindow.return_value=4
        self.assertFalse(desktop.keep_typeset())

    def test_search_results_resize_within_ps_and_closed_epoch_rejects(self):
        desktop=Desktop('http://localhost',Mock());desktop.hwnd=2;desktop.target=1;desktop.gui=Mock()
        desktop.require_menu_tools=Mock();desktop.icons=Mock();desktop.icons.u.GetDpiForWindow.return_value=96
        desktop.gui.GetWindowRect.side_effect=lambda h:(1500,800,1932,1100) if h==2 else (100,100,1900,1100)
        with patch('win32api.GetMonitorInfo',return_value={'Work':(0,0,1920,1040)}):desktop.resize_menu_tools(7,10)
        desktop.gui.SetWindowPos.assert_called_once_with(2,0,1468,556,432,484,0x4|0x10)
        desktop.require_menu_tools.side_effect=RuntimeError('closed')
        with self.assertRaisesRegex(RuntimeError,'closed'):desktop.resize_menu_tools(8,0)
        self.assertEqual(desktop.gui.SetWindowPos.call_count,1)

    def test_tools_caps_closes_instead_of_confirming_a_shape(self):
        desktop=Desktop('http://localhost',Mock());desktop.visible=True;desktop.hwnd=2
        desktop.menu_tools_active=desktop.color_editor_active=True
        desktop._scope=Mock(return_value=True);desktop.hide=Mock(return_value={'message':'closed'});desktop.gui=Mock()
        desktop.toggle();desktop.hide.assert_called_once();desktop.gui.SendMessageTimeout.assert_not_called()

    def test_split_rejects_non_text_unknown_locked_and_multiple_targets_before_opening(self):
        for value in ({'kind':'pixel','layer_ids':[3]}, {'kind':'unknown','layer_ids':[3]},
                      {'kind':'text','layer_ids':[3,4]}, {'kind':'text','layer_ids':[3],'locked':True}):
            with self.subTest(value=value):
                desktop=Desktop('http://localhost',Mock());desktop.visible=True;desktop.menu_epoch=6
                desktop.menu_layer_context=value;desktop.gui=Mock();desktop.require_action_focus=Mock()
                with self.assertRaisesRegex(RuntimeError,'未锁定的文字图层'):desktop.open_menu_tools('split',6)
                desktop.gui.SendMessageTimeout.assert_not_called();self.assertFalse(desktop.menu_tools_active)


@unittest.skipUnless(os.name=='nt' and (ROOT/'native/MenuHost.exe').is_file(),'Windows native menu')
class NativeMenuToolsTests(unittest.TestCase):
    def test_setwindowpos_and_session_change_keep_tool_ready(self):
        import queue,threading,win32gui,win32con as c
        ready=queue.Queue()
        process=subprocess.Popen([str(ROOT/'native/MenuHost.exe')],stdin=subprocess.PIPE,stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,text=True,encoding='utf-8',creationflags=0x08000000)
        threading.Thread(target=lambda:[ready.put(json.loads(line)) for line in process.stdout],daemon=True).start()
        try:
            hwnd=ready.get(timeout=10)['hwnd']
            message=lambda code,wp=0,lp=0:win32gui.SendMessageTimeout(hwnd,code,wp,lp,c.SMTO_ABORTIFHUNG,1000)[1]
            def event(value):
                process.stdin.write(json.dumps(value)+'\n');process.stdin.flush()
            def request():
                deadline=time.monotonic()+4
                while time.monotonic()<deadline:
                    value=ready.get(timeout=max(.01,deadline-time.monotonic()))
                    if value.get('action')=='menu.tools.request':return value
                self.fail('No automatic native search request')
            event({'type':'status','data':{'photoshop':{'connected':True,'uxp_ready':True,'uxp_version':'0.3.65','busy':False},'settings':{'enabled':True,'shortcuts':{}}}})
            for epoch in range(101,104):
                message(0x8011,16|2|64,epoch-1)
                win32gui.SetWindowPos(hwnd,c.HWND_TOP,100,100,620,500,c.SWP_SHOWWINDOW|c.SWP_NOACTIVATE)
                message(0x800d,1,epoch);message(0x8010,1)
                win32gui.SetWindowPos(hwnd,0,100,100,920,620,c.SWP_NOZORDER|c.SWP_NOACTIVATE)
                for event_epoch in (epoch-1,epoch):
                    process.stdin.write(json.dumps({'type':'menu.tools.opened','epoch':event_epoch,'mode':'search'})+'\n')
                    process.stdin.flush()
                deadline=time.monotonic()+3
                while (message(0x801d)&3!=3 or message(0x8012)!=1000) and time.monotonic()<deadline:time.sleep(.01)
                self.assertEqual(message(0x801d)&3,3)
                self.assertEqual(message(0x8012),1000,'A ready tool must also render visible content')
                first=request()
                self.assertEqual(first['session'],epoch)
                self.assertEqual(first['params']['args']['name'],'','Reopen restored a previous input buffer')
                event({'type':'menu.tools.result','epoch':epoch,'request':first['params']['request'],'action':'layers.search','ok':True,'result':{'items':[]}})
                query='中文'+str(epoch)
                time.sleep(.05)
                for char in query:message(0x286,ord(char))
                typed=request()
                self.assertEqual(typed['params']['args']['name'],query)
                event({'type':'menu.tools.result','epoch':epoch,'request':typed['params']['request'],'action':'layers.search','ok':True,'result':{'items':[]}})
                deadline=time.monotonic()+2
                while message(0x801d)&4 and time.monotonic()<deadline:time.sleep(.01)
                self.assertFalse(message(0x801d)&4)
                win32gui.ShowWindow(hwnd,c.SW_HIDE)
        finally:
            process.stdin.close()
            try:process.wait(timeout=5)
            except subprocess.TimeoutExpired:process.kill();process.wait(timeout=5)
            process.stdout.close()
