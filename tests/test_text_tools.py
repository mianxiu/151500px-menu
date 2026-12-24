import asyncio
import unittest
from types import SimpleNamespace
from unittest.mock import Mock,AsyncMock,patch
from backend.text_tools import TextTools,replace_parameters,split_parameters,typography


class TextToolsTests(unittest.IsolatedAsyncioTestCase):
    async def test_scoped_draft_replacement_keeps_existing_plan_and_carries_exact_origins_into_write_plan(self):
        from backend.text_plan import compute

        source='甲😀甲甲\r尾'
        tools=TextTools(SimpleNamespace());tools.available=Mock()
        tools.snapshot={'revision':'r','text':source,'target':{'document_id':3}}
        previous=('old-plan',{'revision':'r'},'text.replace')
        tools.plan=previous
        args={'revision':'r','draft':source,'find':'甲','replacement':'','regex':False,'ignore_case':False,
              'replace_in':[7,10],'only_current':True}
        with patch('backend.text_tools.evaluate',side_effect=compute):
            result=await tools.find(args)
            self.assertIs(tools.plan,previous)
            self.assertEqual(tools.snapshot['text'],source)
            await tools.preview({'revision':'r','draft':result['value'],'operation':'edit',
                                 'source_origins':result['source_origins']})
        self.assertEqual(tools.plan[1]['value'],'甲😀甲\r尾')
        self.assertEqual(tools.plan[1]['origins'],[0,1,2,4,5,6,7])
        self.assertNotIn('source_origins',tools.plan[1])

    async def test_plain_conversion_only_consumes_the_confirmed_object_and_draft(self):
        tools=TextTools(SimpleNamespace())
        conversion={'history':12,'losses':['投影','图层蒙版']}
        tools.snapshot={'revision':'r','vector_object':True,'plain_conversion':conversion}
        plan=('plan',{'revision':'r','value':'甲😀乙'},'text.replace')
        tools.plan=plan
        tools._apply=AsyncMock()
        args={'revision':'r','plan_id':'plan','plain_conversion':conversion}
        for invalid in ({'history':13,'losses':conversion['losses']},{'history':12,'losses':[]},None):
            with self.assertRaises(ValueError):
                await tools.vector({**args,'plain_conversion':invalid})
        for invalid in ({'plan_id':'old'},{'revision':'old'},{'draft':'changed'}):
            with self.assertRaises(ValueError):
                await tools.vector({**args,**invalid})
        tools._apply.assert_not_called()
        self.assertIs(tools.plan,plan)
        await tools.vector(args)
        tools._apply.assert_awaited_once_with({**plan[1],'plain_conversion':conversion},'text.object',None,proof_history=None)
        with self.assertRaises(ValueError):
            await tools.vector(args)
        self.assertEqual(tools._apply.await_count,1)

    async def test_new_plain_text_reuses_one_frozen_modify_call_and_keeps_the_vector_choice(self):
        from backend.text_plan import compute

        target={'document_id':8,'active_layer_id':4,'layer_ids':[4],'session':'s'}
        bridge=SimpleNamespace(execute_text=AsyncMock(return_value={'message':'done'}),
                               execute_text_object=AsyncMock(return_value={'message':'done'}),layer_context={},busy=False)
        app=SimpleNamespace(bridge=bridge,operation_lock=asyncio.Lock(),broadcast=AsyncMock(),
                            desktop=SimpleNamespace(focus_search_result=Mock()))
        tools=TextTools(app);tools.available=Mock()
        snapshot={'revision':'r','target':target,'text':'','new_text':True,'plain_text_create':True}
        tools.snapshot=snapshot
        guard=AsyncMock()
        with patch('backend.text_tools.evaluate',side_effect=compute):
            pending=await tools.preview({'revision':'r','draft':'甲😀','operation':'edit'})
            apply={'revision':'r','plan_id':pending['plan_id'],'position':[.25,.4]}
            await tools.apply(apply,guard)
            with self.assertRaisesRegex(ValueError,'位置由图层控制'):
                await tools.apply(apply,guard)
            tools.snapshot=snapshot
            pending=await tools.preview({'revision':'r','draft':'甲😀','operation':'edit'})
            await tools.vector({**apply,'plan_id':pending['plan_id']},guard)
        payload={'revision':'r','value':'甲😀','count':1,'origins':[0,0,0,0],'new_text':True,'position':[.25,.4]}
        bridge.execute_text.assert_awaited_once_with(target,payload,'text.replace',before_dispatch=guard)
        bridge.execute_text_object.assert_awaited_once_with(target,payload,before_dispatch=guard)

    async def test_natural_text_shape_conversion_is_bounded_by_the_read_descriptor(self):
        tools=TextTools(SimpleNamespace());tools.available=Mock()
        draft='甲😀\n尾'
        tools.snapshot={'revision':'r','text':'甲😀\r尾','native_text_shape':{'kind':'paint'},'list_xmp':''}
        args={'revision':'r','draft':draft,'operation':'edit','text_kind':'box','box_size':[120,45]}
        await tools.preview(args)
        self.assertEqual(tools.plan[1]['text_kind'],'box')
        self.assertEqual(tools.plan[1]['box_size'],[120,45])
        self.assertEqual(tools.plan[1]['origins'],list(range(6)))
        for patch_values in ({'text_kind':'paint','box_size':None},{'box_size':[0,45]},{'box_shift_x':1},
                             {'operation':'split'},{'list_options':None}):
            with self.assertRaises(ValueError):
                await tools.preview({**args,**patch_values})
        tools.snapshot.update(native_text_shape={'kind':'box'},box_size=[120,45])
        await tools.preview({key:value for key,value in {**args,'text_kind':'paint'}.items() if key!='box_size'})
        self.assertEqual(tools.plan[1]['text_kind'],'paint')
        self.assertNotIn('box_size',tools.plan[1])

    async def test_new_paragraph_box_unlocks_indents_only_for_that_draft(self):
        from backend.text_plan import compute
        tools=TextTools(SimpleNamespace());tools.available=Mock()
        tools.snapshot={'revision':'r','text':'','new_text':True,'typography_supported':True,
                        'extended_typography':True,'paragraph_indents_supported':False}
        args={'revision':'r','operation':'edit','draft':'new paragraph','typography':{'startIndent':12}}
        with patch('backend.text_tools.evaluate',side_effect=compute):
            with self.assertRaises(ValueError):await tools.preview(args)
            await tools.preview({**args,'box_size':[100,40]})
            self.assertEqual(tools.plan[1]['box_size'],[100,40])
            self.assertFalse(tools.snapshot['paragraph_indents_supported'])
            with self.assertRaises(ValueError):await tools.preview({**args,'box_size':[0,40]})

    async def test_split_remaps_draft_style_runs_across_omitted_blank_lines(self):
        tools=TextTools(SimpleNamespace());tools.available=Mock()
        tools.snapshot={'revision':'r','text':'甲,\r\r😀尾','typography_supported':True,
                        'typography_runs_supported':True,'style_scope_supported':True}
        args={'revision':'r','operation':'split','draft':'甲,\n\n😀尾','mode':'lines','groups':'1,2,3',
              'separator':'','layout':'lines','typography_runs':[{'range':[4,6],'size':30}]}
        with self.assertRaisesRegex(ValueError,'更新执行插件'):
            await tools.preview(args)
        tools.snapshot['split_typography_supported']=True
        await tools.preview(args)
        self.assertEqual(tools.plan[2],'text.split')
        self.assertEqual(tools.plan[1]['value'],'甲,\r😀尾')
        self.assertEqual(tools.plan[1]['typography_runs'],[{'range':[3,5],'size':30}])
        self.assertEqual(split_parameters(tools.plan[1]),tools.plan[1])

    async def test_extended_styles_require_capability_and_preserve_plan(self):
        from backend.text_plan import compute
        tools=TextTools(SimpleNamespace());tools.available=Mock()
        tools.snapshot={'revision':'r','text':'abc','typography_supported':True,'style_scope_supported':True,
                        'paragraph_alignment_supported':True}
        fields={'align':'center','baselineShift':-2.5,'horizontalScale':80,'verticalScale':120,'leading':'auto'}
        args={'revision':'r','operation':'edit','draft':'abc','typography':{'range':[0,1],**fields}}
        with patch('backend.text_tools.evaluate',side_effect=compute):
            with self.assertRaisesRegex(ValueError,'更新插件'):await tools.preview(args)
            tools.snapshot['extended_typography']=True
            await tools.preview(args)
            self.assertEqual(tools.plan[1]['typography'],args['typography'])
        for invalid in ({'align':'other'},{'horizontalScale':0},{'verticalScale':1001},{'baselineShift':-1297}):
            with self.assertRaises(ValueError):typography(invalid)

    async def test_paragraph_indents_are_capability_and_list_bounded(self):
        from backend.text_list import write
        from backend.text_plan import compute
        from tests.test_text_list import OPTIONS
        tools=TextTools(SimpleNamespace());tools.available=Mock()
        tools.snapshot={'revision':'r','text':'abc','typography_supported':True,'style_scope_supported':True}
        args={'operation':'edit','revision':'r','draft':'abc','typography':{'range':[0,2],'startIndent':12,'endIndent':9,'firstLineIndent':'-3.5'}}
        with patch('backend.text_tools.evaluate',side_effect=compute):
            with self.assertRaisesRegex(ValueError,'支持段落缩进'):await tools.preview(args)
            tools.snapshot['paragraph_indents_supported']=True
            await tools.preview(args)
            self.assertEqual(tools.plan[1]['typography'],{**args['typography'],'firstLineIndent':-3.5})
            tools.snapshot['list_xmp']=write('',OPTIONS)
            with self.assertRaisesRegex(ValueError,'列表使用自身的段落对齐、缩进与断字设置'):await tools.preview(args)
            await tools.preview({**args,'typography':{'endIndent':5}})
            self.assertEqual(tools.plan[1]['typography'],{'endIndent':5})
        for values in ({'startIndent':-1},{'endIndent':-1},{'firstLineIndent':-1297},{'endIndent':'nan'}):
            with self.assertRaises(ValueError):typography(values)

    def test_advanced_typography_accepts_only_supported_descriptor_values(self):
        style={'autoKern':'opticalKern','color':[0,130,255],'align':'justifyLeft','hyphenate':False,
               'baseline':'superScript','fontCaps':'smallCaps','underline':'underlineOnLeftInVertical'}
        self.assertEqual(typography(style),style)
        for invalid in ({'color':[0,256,0]},{'color':[True,0,0]},{'autoKern':'manualKern'},
                        {'hyphenate':1},{'align':'justifyOther'}):
            with self.assertRaises(ValueError):typography(invalid)

    async def test_style_only_kerning_and_opentype_plan_keeps_the_same_origins(self):
        tools=TextTools(SimpleNamespace());tools.available=Mock()
        tools.snapshot={'revision':'r','text':'AV','typography_supported':True,
                        'advanced_typography':True,'opentype_supported':True,'kerning_supported':True}
        args={'operation':'edit','revision':'r','draft':'AV','kerning':[[1,0]],
              'typography':{'fractions':True,'figureStyle':'tabularOldStyle'}}
        with patch('backend.text_tools.evaluate') as worker:
            await tools.preview(args)
            worker.assert_not_called()
        self.assertEqual(tools.plan[1]['origins'],[0,1,2])
        self.assertEqual(replace_parameters(tools.plan[1])['kerning'],[[1,0]])
        for invalid in ([[1,True]],[[0,0]],[[1,0],[1,None]],[[1,1001]]):
            with self.assertRaises(ValueError):await tools.preview({**args,'kerning':invalid})

    async def test_processed_result_keeps_scoped_styles_between_replacements(self):
        from backend.text_plan import compute
        tools=TextTools(SimpleNamespace());tools.available=Mock()
        tools.snapshot={'revision':'r','text':'x😀BxC','typography_supported':True,
                        'typography_runs_supported':True,'style_scope_supported':True}
        args={'operation':'replace','revision':'r','draft':'x😀BxC','find':'x','replacement':'ZZ','regex':False,'ignore_case':False,
              'typography_runs':[{'range':[1,4],'size':18},{'range':[5,7],'tracking':52}]}
        with patch('backend.text_tools.evaluate',side_effect=compute):
            result=await tools.preview(args)
            self.assertEqual(result['value'],'ZZ😀BZZC')
            self.assertEqual(result['draft_origins'],[0,0,1,2,3,4,4,5,6])
            self.assertEqual(tools.plan[1]['typography_runs'],[
                {'range':[2,5],'size':18},{'range':[7,9],'tracking':52}])
            await tools.preview({**args,'replacement':'','typography_runs':[{'range':[0,1],'size':18}]})
            self.assertNotIn('typography_runs',tools.plan[1])
            with self.assertRaisesRegex(ValueError,'排版选区已改变'):
                await tools.preview({**args,'typography_runs':[{'range':[2,4],'size':18}]})
            self.assertIsNone(tools.plan)

    async def test_hovered_font_plan_cannot_be_written_or_converted(self):
        tools=TextTools(SimpleNamespace());tools.available=Mock()
        tools.snapshot={'revision':'r','text':'AV','typography_supported':True,'proof_available':True}
        draft={'operation':'edit','revision':'r','draft':'AV','typography':{'fontPostScriptName':'Arial-BoldMT'}}
        preview=await tools.preview({**draft,'font_preview':True})
        target={'revision':'r','plan_id':preview['plan_id']}
        with self.assertRaises(ValueError):await tools.apply(target)
        with self.assertRaises(ValueError):await tools.vector(target)
        selected=await tools.preview(draft)
        self.assertNotEqual(preview['plan_id'],selected['plan_id'])
        self.assertIsNone(tools.transient_plan)

    async def test_style_plan_survives_write_validation(self):
        from backend.text_plan import compute
        from backend.text_tools import style_summary
        app=SimpleNamespace(operation_lock=asyncio.Lock(),desktop=SimpleNamespace(focus_search_result=Mock()),
            bridge=SimpleNamespace(execute_text=AsyncMock(return_value={}),busy=False,layer_context={}),broadcast=AsyncMock())
        tools=TextTools(app);tools.available=Mock()
        tools.snapshot={'revision':'r','text':'ab','target':{},'typography_supported':True}
        raw={'textStyleRange':[{'from':0,'to':1,'textStyle':{'size':{'_unit':'pixelsUnit','_value':50},'fontPostScriptName':'Alpha'}},
                               {'from':1,'to':2,'textStyle':{'size':{'_unit':'pointsUnit','_value':12},'fontPostScriptName':'Beta'}}],
             'paragraphStyleRange':[{'from':0,'to':2,'paragraphStyle':{}}]}
        summary=style_summary(raw,300)
        self.assertEqual(summary['size'],'12');self.assertEqual(summary['fontPostScriptName'],'混合')
        with patch('backend.text_tools.evaluate',side_effect=compute):
            args={'operation':'edit','revision':'r','draft':'ab','typography':{'tracking':'-15'}}
            with self.assertRaises(ValueError):await tools.preview({**args,'typography':{'size':'nan'}})
            plan=await tools.preview(args)
            await tools.apply({'revision':'r','plan_id':plan['plan_id']})
        self.assertEqual(replace_parameters(app.bridge.execute_text.call_args.args[1])['typography'],{'tracking':-15})

    async def test_list_plan_is_private_persistent_and_derived_from_current_read(self):
        from backend.text_list import read
        from backend.text_plan import compute
        from tests.test_text_list import OPTIONS,FOREIGN
        app=SimpleNamespace(operation_lock=asyncio.Lock(),desktop=SimpleNamespace(focus_search_result=Mock()),
            bridge=SimpleNamespace(execute_text=AsyncMock(return_value={}),busy=False,layer_context={}),broadcast=AsyncMock())
        tools=TextTools(app);tools.available=Mock();target={'session':'s','document_id':1,'layer_ids':[2],'active_layer_id':2}
        tools.snapshot={'revision':'r','text':'current PS text','target':target,'list_xmp':FOREIGN,'list_paragraphs':[{'from':0,'to':16,'start':12,'first':3}]}
        with patch('backend.text_tools.evaluate',side_effect=compute):
            result=await tools.preview({'revision':'r','draft':'current PS text','operation':'list',**OPTIONS})
        self.assertNotIn('list_xmp',result);app.bridge.execute_text.assert_not_called()
        await tools.apply({'revision':'r','plan_id':result['plan_id']})
        payload=app.bridge.execute_text.call_args.args[1]
        self.assertEqual(read(payload['list_xmp']),OPTIONS);self.assertNotIn('list_options',payload)
        self.assertEqual(replace_parameters(payload,allow_xmp=True),payload)
        with self.assertRaises(ValueError):replace_parameters(payload)
        tools.snapshot={'revision':'r','text':'current PS text','target':target,'list_xmp':FOREIGN,'list_paragraphs':[{'from':0,'to':16,'start':12,'first':3}]}
        with patch('backend.text_tools.evaluate',side_effect=compute):
            await tools.write({'revision':'r','draft':'continue editing','list_options':{**OPTIONS,'start':'4'}})
        carried=app.bridge.execute_text.call_args.args[1]
        self.assertEqual(carried['value'],'continue editing');self.assertEqual(read(carried['list_xmp']),{**OPTIONS,'start':4})
        tools.snapshot={'revision':'r','text':'current PS text','target':target}
        with patch('backend.text_tools.evaluate',side_effect=compute):
            with self.assertRaisesRegex(ValueError,'0.3.81'):await tools.preview({'revision':'r','draft':'new','operation':'list',**OPTIONS})
        self.assertIsNone(tools.plan)

    async def test_editing_managed_list_rebases_ranges_before_removal(self):
        from backend.text_list import formatting,layout,write
        from backend.text_plan import compute
        from tests.test_text_list import OPTIONS
        app=SimpleNamespace(operation_lock=asyncio.Lock(),desktop=SimpleNamespace(focus_search_result=Mock()),
            bridge=SimpleNamespace(execute_text=AsyncMock(return_value={}),busy=False,layer_context={}),broadcast=AsyncMock())
        tools=TextTools(app);tools.available=Mock();target={'session':'s','document_id':1,'layer_ids':[2],'active_layer_id':2}
        original='one\rtwo'
        list_plan=compute(original,{'revision':'r','draft':original,'operation':'list',**OPTIONS})
        base=[{'from':0,'to':4,'start':12,'first':3},{'from':4,'to':8,'start':24,'first':-2}]
        _,xml=formatting(list_plan['value'],list_plan['origins'],base,write('',OPTIONS),True)
        tools.snapshot={'revision':'r','text':list_plan['value'],'target':target,'list_xmp':xml,'list_paragraphs':layout(xml)}
        draft='3.\ta much longer first line\n4.\ttwo'
        with patch('backend.text_tools.evaluate',side_effect=compute):
            await tools.write({'revision':'r','draft':draft})
            payload=app.bridge.execute_text.call_args.args[1]
            rebased=layout(payload['list_xmp'])
            self.assertEqual(rebased[1]['from'],draft.index('\n')+1)
            tools.snapshot={'revision':'r2','text':payload['value'],'target':target,'list_xmp':payload['list_xmp'],'list_paragraphs':rebased}
            removal=await tools.preview({'revision':'r2','draft':draft,'operation':'list',**OPTIONS,'kind':'remove'})
            await tools.apply({'revision':'r2','plan_id':removal['plan_id']})
        removed=app.bridge.execute_text.call_args.args[1]
        self.assertEqual([row['start'] for row in removed['list_layout']['paragraphs']],[12,24])
        self.assertEqual([row['first'] for row in removed['list_layout']['paragraphs']],[3,-2])
        self.assertIsNone(layout(removed['list_xmp']))

    async def test_write_current_draft_is_independent_of_an_invalid_split_and_is_one_shot(self):
        from backend.text_plan import compute
        app=SimpleNamespace(operation_lock=asyncio.Lock(),desktop=SimpleNamespace(focus_search_result=Mock()),
            bridge=SimpleNamespace(execute_text=AsyncMock(return_value={'message':'done'}),busy=False,layer_context={}),broadcast=AsyncMock())
        tools=TextTools(app);tools.available=Mock();target={'session':'s','document_id':1,'layer_ids':[2],'active_layer_id':2}
        tools.snapshot={'revision':'r','text':'original','target':target};draft='one\ntwo\nthree\nfour'
        with patch('backend.text_tools.evaluate',side_effect=compute):
            with self.assertRaises(ValueError):await tools.preview({'revision':'r','draft':draft,'operation':'split','mode':'lines','groups':'1','separator':'','layout':'original'})
            self.assertIsNone(tools.plan);app.bridge.execute_text.assert_not_called()
            guard=AsyncMock();await tools.write({'revision':'r','draft':draft},menu_guard=guard)
            self.assertEqual(app.bridge.execute_text.call_args.args[2],'text.replace')
            self.assertEqual(app.bridge.execute_text.call_args.args[1]['value'],'one\rtwo\rthree\rfour')
            self.assertNotIn('breaks',app.bridge.execute_text.call_args.args[1])
            guard.assert_awaited_once();app.desktop.focus_search_result.assert_called_once_with(keep_menu=True)
            with self.assertRaises(ValueError):await tools.write({'revision':'r','draft':draft})
            app.bridge.execute_text.assert_awaited_once()

    async def test_direct_write_validates_draft_and_honors_the_menu_guard(self):
        from backend.text_plan import compute
        app=SimpleNamespace(operation_lock=asyncio.Lock(),desktop=SimpleNamespace(focus_search_result=Mock()),
            bridge=SimpleNamespace(execute_text=AsyncMock(),busy=False),broadcast=AsyncMock())
        tools=TextTools(app);tools.available=Mock();tools.snapshot={'revision':'r','text':'a','target':{}}
        with patch('backend.text_tools.evaluate',side_effect=compute):
            for args in ({'revision':'r','draft':''},{'revision':'r','draft':'x','operation':'split'},{'revision':'old','draft':'x'}):
                with self.assertRaises(ValueError):await tools.write(args)
            with self.assertRaisesRegex(RuntimeError,'closed'):await tools.write({'revision':'r','draft':'x'},menu_guard=AsyncMock(side_effect=RuntimeError('closed')))
        app.bridge.execute_text.assert_not_called();app.desktop.focus_search_result.assert_not_called();self.assertIsNone(tools.plan)

    async def test_preview_is_local_and_apply_consumes_exact_validated_plan_once(self):
        app=SimpleNamespace(operation_lock=asyncio.Lock(),desktop=SimpleNamespace(focus_search_result=Mock()),
            bridge=SimpleNamespace(execute_text=AsyncMock(return_value={'message':'done'}),busy=False,layer_context={}),broadcast=AsyncMock())
        tools=TextTools(app);tools.available=Mock();target={'session':'s','document_id':1,'layer_ids':[2],'active_layer_id':2}
        tools.snapshot={'revision':'r','text':'a','target':target}
        params={'revision':'r','draft':'猫','operation':'edit'}
        from backend.text_plan import compute
        with patch('backend.text_tools.evaluate',side_effect=compute):result=await tools.preview(params)
        app.bridge.execute_text.assert_not_called();self.assertEqual(result['preview'],'猫');self.assertEqual(result['matches'],[])
        with self.assertRaises(ValueError):await tools.apply({'revision':'r','plan_id':'old'})
        request={'revision':'r','plan_id':result['plan_id']}
        await tools.apply(request);app.bridge.execute_text.assert_awaited_once()
        self.assertEqual(app.bridge.execute_text.call_args.args[1]['value'],'猫')
        with self.assertRaises(ValueError):await tools.apply(request)

    async def test_failed_or_late_preview_cannot_leave_an_applicable_plan(self):
        tools=TextTools(SimpleNamespace());tools.available=Mock();saved={'revision':'r','text':'a'};tools.snapshot=saved
        tools.plan=('old',{},'text.replace')
        with patch('backend.text_tools.evaluate',side_effect=ValueError('bad regex')):
            with self.assertRaisesRegex(ValueError,'bad regex'):await tools.preview({'revision':'r','draft':'b','operation':'edit'})
        self.assertIsNone(tools.plan)
        def changed(*_):tools.snapshot=None;return {}
        with patch('backend.text_tools.evaluate',side_effect=changed):
            with self.assertRaisesRegex(ValueError,'已改变'):await tools.preview({'revision':'r','draft':'b','operation':'edit'})
        self.assertIsNone(tools.plan)

    def test_validated_replacement_is_bounded(self):
        params={'revision':'s:1','find':'猫','replacement':''}
        self.assertEqual(replace_parameters(params),params)
        for value in ({},[],{**params,'find':''},{**params,'find':'x'*201},{**params,'replacement':'x'*501},{**params,'extra':True}):
            with self.assertRaises(ValueError):replace_parameters(value)

    async def test_read_clears_stale_preview_and_releases_after_failure(self):
        app=SimpleNamespace(bridge=SimpleNamespace(transport=SimpleNamespace(call=Mock(side_effect=RuntimeError('failed')))))
        tools=TextTools(app);tools.available=Mock();tools.snapshot={'revision':'old'}
        with self.assertRaisesRegex(RuntimeError,'failed'):await tools.read({})
        self.assertIsNone(tools.snapshot);self.assertFalse(tools.reading)

    async def test_replace_binds_original_read_target_and_rejects_repeat(self):
        app=SimpleNamespace(operation_lock=asyncio.Lock(),desktop=SimpleNamespace(focus_search_result=Mock()),
            bridge=SimpleNamespace(execute_text=AsyncMock(return_value={'message':'done'}),busy=False,layer_context={}),broadcast=AsyncMock())
        tools=TextTools(app);tools.available=Mock();target={'session':'s','document_id':1,'layer_ids':[2],'active_layer_id':2}
        tools.snapshot={'revision':'s:1','target':target}
        args={'revision':'s:1','find':'a','replacement':'b'}
        await tools.replace(args);app.bridge.execute_text.assert_awaited_once_with(target,args,'text.replace')
        with self.assertRaises(ValueError):await tools.replace(args)
        self.assertFalse(app.operation_lock.locked());self.assertIsNone(tools.snapshot)

    async def test_proof_pins_history_without_focusing_or_consuming_plan(self):
        memory=Mock()
        bridge=SimpleNamespace(execute_text=AsyncMock(side_effect=[{'frame':(memory,{'history':72})},
            {'frame':(memory,{'history':72,'scale':4})},{}]),busy=False,layer_context={})
        app=SimpleNamespace(operation_lock=asyncio.Lock(),desktop=SimpleNamespace(focus_search_result=Mock()),bridge=bridge,broadcast=AsyncMock())
        tools=TextTools(app);tools.available=Mock();guard=AsyncMock()
        tools.snapshot={'revision':'r','text':'one','target':{},'proof_available':True,'proof_size':[600,440]}
        from backend.text_plan import compute
        with patch('backend.text_tools.evaluate',side_effect=compute):
            plan=await tools.preview({'revision':'r','draft':'two','operation':'edit'})
        args={'revision':'r','plan_id':plan['plan_id']}
        with self.assertRaises(ValueError):await tools.proof({**args,'plan_id':'stale'},guard)
        with self.assertRaisesRegex(ValueError,'原尺寸预览'):await tools.proof({**args,'scale':4},guard)
        self.assertEqual(await tools.proof(args,guard),(memory,{'history':72,'plan_id':args['plan_id']}))
        app.desktop.focus_search_result.assert_not_called()
        self.assertEqual(bridge.execute_text.await_args.args[2],'text.proof')
        params=bridge.execute_text.await_args.args[1]
        _,frame=await tools.proof({**args,'scale':4},guard)
        self.assertEqual(frame['scale'],4)
        bridge.execute_text.assert_awaited_with({},params,'text.proof',before_dispatch=guard,proof_history=72,proof_scale=4)
        with self.assertRaisesRegex(ValueError,'分辨率'):await tools.proof({**args,'scale':8},guard)
        await tools.apply(args,guard)
        bridge.execute_text.assert_awaited_with({},params,'text.replace',before_dispatch=guard,proof_history=72)

    async def test_unverified_target_never_submits_proof(self):
        tools=TextTools(SimpleNamespace());tools.available=Mock()
        tools.snapshot={'text':'one','revision':'r','target':{}}
        from backend.text_plan import compute
        with patch('backend.text_tools.evaluate',side_effect=compute):
            plan=await tools.preview({'revision':'r','draft':'two','operation':'edit'})
        with self.assertRaises(ValueError):
            await tools.proof({'revision':'r','plan_id':plan['plan_id']},AsyncMock())

    async def test_apply_text_and_table_checks_one_plan_and_dispatches_once(self):
        bridge=SimpleNamespace(execute_text_object=AsyncMock(return_value={'verified':True}),
                               busy=False,layer_context={})
        app=SimpleNamespace(operation_lock=asyncio.Lock(),desktop=SimpleNamespace(focus_search_result=Mock()),
                            bridge=bridge,broadcast=AsyncMock())
        tools=TextTools(app);tools.available=Mock()
        tools.snapshot={'revision':'r','text':'A','target':{'document_id':13}}
        edit={'revision':'r','value':'B','origins':[0,0],'count':1}
        tools.plan=('new',dict(edit),'text.replace')
        args={'revision':'r','plan_id':'old','cells':[['A1']],'position':[0.4,0.7]}
        with self.assertRaisesRegex(ValueError,'预览已改变'):
            await tools.table(args)
        bridge.execute_text_object.assert_not_awaited()
        await tools.table({**args,'plan_id':'new'})
        bridge.execute_text_object.assert_awaited_once_with({'document_id':13},{
            'revision':'r','cells':[['A1']],'position':[0.4,0.7],'text_edit':edit})
        with self.assertRaisesRegex(ValueError,'预览已改变'):
            await tools.table({**args,'plan_id':'new'})

    async def test_table_proof_binds_cells_before_zoom_and_commit(self):
        memory=Mock()
        bridge=SimpleNamespace(execute_text_object=AsyncMock(side_effect=[
            {'frame':(memory,{'history':72})},{'frame':(memory,{'history':72,'scale':4})},{}]),
            busy=False,layer_context={})
        app=SimpleNamespace(operation_lock=asyncio.Lock(),desktop=SimpleNamespace(focus_search_result=Mock()),
            bridge=bridge,broadcast=AsyncMock())
        tools=TextTools(app);tools.available=Mock();guard=AsyncMock()
        tools.snapshot={'revision':'r','text':'','target':{},'object_proof':True,'proof_size':[600,440],
                        'table':[['original']],'vector_object':True,'object_source':{},'object_render':'a'*64}
        draft={'revision':'r','cells':[['updated']]}
        self.assertEqual(await tools.proof(draft,guard),(memory,{'history':72,'table':True}))
        with self.assertRaisesRegex(ValueError,'原尺寸预览'):
            await tools.proof({'revision':'r','cells':[['changed']],'scale':4},guard)
        await tools.proof({**draft,'scale':4},guard)
        app.desktop.focus_search_result.assert_not_called()
        payload={**draft,'object_source':{},'object_render':'a'*64}
        bridge.execute_text_object.assert_awaited_with({},payload,before_dispatch=guard,proof_scale=4,proof_history=72)
        await tools.table(draft,guard)
        bridge.execute_text_object.assert_awaited_with({},payload,before_dispatch=guard,proof_history=72)

    def test_split_offsets_are_bounded_and_ordered(self):
        self.assertEqual(split_parameters({'revision':'s:1','breaks':[3,8]})['breaks'],[3,8])
        for ends in ([1],[True,3],[3,3],[3,2],[0,3],[3,20001],list(range(1,66))):
            with self.assertRaises(ValueError):split_parameters({'revision':'s:1','breaks':ends})

    async def test_only_new_text_reads_forward_local_font_preferences(self):
        target={'document_id':1,'active_layer_id':2,'layer_ids':[2],'session':'s'}
        snapshot={'text':'','name':'new','revision':'r','new_text':True,'target':target}
        call=Mock(return_value={'session':'s','text':snapshot})
        tools=TextTools(SimpleNamespace(bridge=SimpleNamespace(transport=SimpleNamespace(call=call))))
        tools.available=Mock()
        style={'font':'Example-Regular','family':'Example','size':18.25}
        await tools.read({},new_text=True,new_text_style=style)
        call.assert_called_once_with('inspect',text_inspect=True,new_text=True,new_text_style=style)
        call.reset_mock()
        with self.assertRaises(ValueError):await tools.read({},new_text=True,new_text_style={'size':True})
        call.assert_not_called()
        await tools.read({},new_text_style=style)
        call.assert_called_once_with('inspect',text_inspect=True)

    async def test_read_rejects_wrong_session_before_exposing_preview(self):
        value={'session':'new','text':{'text':'a','name':'source','revision':'x','target':{'session':'old','document_id':1,'active_layer_id':2,'layer_ids':[2]}}}
        tools=TextTools(SimpleNamespace(bridge=SimpleNamespace(transport=SimpleNamespace(call=Mock(return_value=value)))));tools.available=Mock()
        with self.assertRaisesRegex(RuntimeError,'会话不一致'):await tools.read({})
        self.assertIsNone(tools.snapshot)

    async def test_paragraph_metrics_use_source_pixels_at_document_resolution(self):
        raw={'textStyleRange':[{'from':0,'to':1,'textStyle':{'size':{'_unit':'pixelsUnit','_value':28}}}],
             'paragraphStyleRange':[{'from':0,'to':1,'paragraphStyle':{}}]}
        snapshot={'text':'a','name':'body','revision':'x','typography_supported':True,'resolution':144,
                  'box_size':[240,160],'style_source':raw,
                  'target':{'session':'s','document_id':1,'active_layer_id':2,'layer_ids':[2]}}
        bridge=SimpleNamespace(transport=SimpleNamespace(call=Mock(return_value={'session':'s','text':snapshot})))
        tools=TextTools(SimpleNamespace(bridge=bridge));tools.available=Mock()
        received=await tools.read({})
        self.assertEqual((received['box_size'],received['box_font_pixels']),([240,160],28))
        self.assertEqual(received['styles']['size'],'14')
        snapshot['box_size']=None
        self.assertNotIn('box_font_pixels',await tools.read({}))

    async def test_multi_text_read_and_mixed_color_batch_apply(self):
        target={'session':'s','document_id':1,'active_layer_id':10,'layer_ids':[10,11]}
        raw1={
            'textStyleRange':[
                {'from':0,'to':2,'textStyle':{'fontPostScriptName':'Alpha','size':{'_unit':'pointsUnit','_value':18},'color':{'_obj':'RGBColor','red':255,'grain':0,'blue':0}}},
                {'from':2,'to':5,'textStyle':{'fontPostScriptName':'Alpha','size':{'_unit':'pointsUnit','_value':18},'color':{'_obj':'RGBColor','red':0,'grain':85,'blue':255}}},
            ],
            'paragraphStyleRange':[{'from':0,'to':5,'paragraphStyle':{'align':{'_enum':'alignmentType','_value':'left'}}}],
        }
        raw2={
            'textStyleRange':[
                {'from':0,'to':4,'textStyle':{'fontPostScriptName':'Alpha','size':{'_unit':'pointsUnit','_value':14},'color':{'_obj':'RGBColor','red':255,'grain':0,'blue':0}}},
            ],
            'paragraphStyleRange':[{'from':0,'to':4,'paragraphStyle':{'align':{'_enum':'alignmentType','_value':'left'}}}],
        }
        snapshot={
            'multi_text':True,'text':'','name':'2 个文字图层','revision':'s:multi:1','target':target,
            'resolution':72,'typography_supported':True,'style_scope_supported':True,'typography_runs_supported':True,
            'advanced_typography':True,'extended_typography':True,'opentype_supported':True,'text_rgb':True,
            'layers':[
                {'layer_id':10,'name':'标题','text':'限时特惠','resolution':72,'paragraph_alignment_supported':True,'paragraph_indents_supported':False,'style_source':raw1},
                {'layer_id':11,'name':'副标','text':'抢购中','resolution':72,'paragraph_alignment_supported':True,'paragraph_indents_supported':False,'style_source':raw2},
            ],
        }
        execute=AsyncMock(return_value={'result':'{"verified":true,"count":2,"layer_ids":[10,11]}','message':'已处理'})
        bridge=SimpleNamespace(transport=SimpleNamespace(call=Mock(return_value={'session':'s','text':snapshot})),
                               execute_text=execute,busy=False,layer_context={'kind':'text','layer_ids':[10,11]})
        app=SimpleNamespace(bridge=bridge,operation_lock=asyncio.Lock(),broadcast=AsyncMock(),
                            desktop=SimpleNamespace(focus_search_result=Mock(),layer_context={}))
        tools=TextTools(app);tools.available=Mock()
        received=await tools.read({})
        self.assertTrue(received['multi_text'])
        self.assertEqual(len(received['layers']),2)
        self.assertEqual(received['styles']['color'],'混合')
        self.assertEqual(received['styles']['fontPostScriptName'],'Alpha')
        self.assertEqual(received['layers'][0]['styles']['color'],'混合')
        self.assertEqual(received['layers'][1]['styles']['color'],'#FF0000')
        self.assertNotIn('style_source',received['layers'][0])
        res=await tools.multi_apply({
            'revision':'s:multi:1',
            'edits':[
                {'layer_id':10,'draft':'限时特惠','typography_runs':[{'range':[0,2],'color':[16,180,96]}]},
                {'layer_id':11,'draft':'抢购中','typography_runs':[{'range':[0,4],'color':[16,180,96]}]},
            ],
        })
        self.assertIn('result',res)
        execute.assert_awaited_once()
        dispatched_target,dispatched_params,dispatched_cmd=execute.await_args.args
        self.assertEqual(dispatched_target,target)
        self.assertEqual(dispatched_cmd,'text.replace')
        self.assertEqual(len(dispatched_params['multi_edits']),2)
        self.assertEqual(dispatched_params['multi_edits'][0]['typography_runs'],[{'color':[16,180,96],'range':[0,2]}])
        self.assertEqual(dispatched_params['multi_edits'][1]['typography_runs'],[{'color':[16,180,96],'range':[0,4]}])
