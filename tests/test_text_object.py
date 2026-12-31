import copy
from io import BytesIO
import unittest
import asyncio
import hashlib,json,subprocess
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import Mock,AsyncMock,patch
from xml.dom import minidom
from backend import text_object,text_list
from tests.test_text_list import FOREIGN,OPTIONS

SOURCE={'schema':1,'canvas':{'width':600,'height':400,'resolution':300,'mode':'RGB','depth':8,'profile':'sRGB IEC61966-2.1'},
        'layer':{'name':'中文列表','xmp':'','text':{'_obj':'textLayer','textKey':'中😀文\rItem','textStyleRange':[{'from':0,'to':10,'textStyle':{'fontPostScriptName':'MicrosoftYaHei','size':{'_unit':'pointsUnit','_value':14},'tracking':20}}],
                 'paragraphStyleRange':[{'from':0,'to':10,'paragraphStyle':{'startIndent':{'_unit':'pointsUnit','_value':12},'futureProperty':True}}]}}}


class TextObjectTests(unittest.TestCase):
    def test_split_binds_utf16_mixed_styles_and_verifies_group_boundaries(self):
        initial=copy.deepcopy(SOURCE)
        raw=initial['layer']['text']
        def style(start,end,weight,size):
            return {'from':start,'to':end,'textStyle':{'fontStyleName':weight,'size':{'_unit':'pointsUnit','_value':size}}}
        raw['textStyleRange']=[style(0,1,'Bold',36),style(1,5,'Regular',18),style(5,7,'Bold',48),style(7,10,'Italic',12)]
        raw['paragraphStyleRange']=[{'from':0,'to':5,'paragraphStyle':{'align':'right'}},{'from':5,'to':10,'paragraphStyle':{'align':'center'}}]
        initial['layer']['xmp']=text_list._write('', 'layout', {'schema':1,'paragraphs':[
            {'from':0,'to':5,'start':12,'first':-6},{'from':5,'to':10,'start':25,'first':-4}]})
        xml=minidom.parseString(text_object.write(FOREIGN,initial))
        desc=xml.getElementsByTagNameNS(text_list.RDF,'Description')[-1]
        desc.setAttribute('xmlns:pxText',text_object.NAMESPACE)
        desc.setAttributeNS(text_object.NAMESPACE,'pxText:render','a'*64)
        groups=[]
        for start,end,par in [(0,4,0),(5,9,1)]:
            part=copy.deepcopy(raw)
            part['textKey']=raw['textKey'].encode('utf-16-le')[start*2:end*2].decode('utf-16-le')
            part['textStyleRange']=[{**r,'from':max(r['from']-start,0),'to':min(r['to']-start,end-start+1)}
                                     for r in raw['textStyleRange'] if start<=r['from']<end]
            part['paragraphStyleRange']=[{**raw['paragraphStyleRange'][par],'from':0,'to':end-start+1}]
            groups.append({'from':start,'to':end,'text':part})
        prepared={'source':initial,'before_xmp':xml.toxml(),'before_render':'a'*64,'kind':'smart-object','split_groups':groups}
        params={'breaks':[5,9]}
        out=text_object.split_sources(initial,params,prepared)
        self.assertEqual([text_object.read(obj['xmp']) for obj in out],[obj['source'] for obj in out])
        self.assertNotEqual(out[0]['source_sha256'],out[1]['source_sha256'])
        for i,expected in enumerate([[(36,'Bold'),(18,'Regular')],[(48,'Bold'),(12,'Italic')]]):
            layer=out[i]['source']['layer']
            self.assertEqual([(r['textStyle']['size']['_value'],r['textStyle']['fontStyleName']) for r in layer['text']['textStyleRange']],expected)
            self.assertEqual(text_list.layout(layer['xmp']),[{'from':0,'to':5,'start':[12,25][i],'first':[-6,-4][i]}])
            self.assertEqual(layer['text']['paragraphStyleRange'][0]['paragraphStyle']['align'],['right','center'][i])
        for invalid in ({'split_groups':groups[::-1]},{'before_render':'b'*64},{'split_groups':[groups[0]]}):
            with self.assertRaises(ValueError):text_object.split_sources(initial,params,{**prepared,**invalid})
        with self.assertRaises(ValueError):text_object.split_sources(initial,{'breaks':[2,9]},prepared)

    def test_split_embedded_identity_only_masks_document_ids_and_clocks(self):
        from backend.text_object_native import _embedded_payload_digest
        def pdf(digit=b'1', paint=b'0.5 g',font=b'Helvetica',pagesize=b'600',author=b'Codex',
                minute=False,extra=b'',eol=b'\n',metadata_first=False):
            uid=b'uuid:'+b'00000000-0000-4000-8000-'+digit*12
            clock=b'2026-12-07T13:10'+(b'' if minute else b':0'+digit)+b'+08:00'
            xmp=(b'<x:xmpmeta>'+extra+b''.join(b'<xmp:'+key+b'>'+clock+b'</xmp:'+key+b'>'
                 for key in (b'CreateDate',b'ModifyDate',b'MetadataDate'))+
                 b''.join(b'<xmpMM:'+key+b'>'+uid+b'</xmpMM:'+key+b'>'
                 for key in (b'DocumentID',b'InstanceID'))+b'</x:xmpmeta>')
            stamp=b"(D:2026120713100"+digit+b"+08'00')"
            objects=[b'<</Type/Catalog/Pages 2 0 R/Metadata 6 0 R>>',b'<</Type/Pages/Kids[3 0 R]/Count 1>>',
                     b'<</Type/Page/Parent 2 0 R/MediaBox[0 0 '+pagesize+b' 400]/Resources<</Font<</F1 4 0 R>>>>/Contents 5 0 R>>',
                     b'<</Type/Font/Subtype/Type1/BaseFont/'+font+b'>>',
                     b'<</Length '+str(len(paint)).encode()+b'>>stream\n'+paint+b'\nendstream',
                     b'<</Type/Metadata/Subtype/XML/Length '+str(len(xmp)).encode()+b'>>stream\n'+xmp+b'\nendstream',
                     b'<</CreationDate'+stamp+b'/ModDate'+stamp+b'/Author('+author+b')>>']
            data=b'%PDF-1.5\n'
            offsets=[0]*len(objects)
            order=[1,6,2,3,5,4,7] if metadata_first else range(1,8)
            for i in order:
                value=objects[i-1]
                offsets[i-1]=len(data)
                data+=str(i).encode()+b' 0 obj\n'+value+b'\nendobj\n'
            start=len(data)
            end=b' \n' if eol==b'\n' else eol
            return (data+b'xref'+eol+b'0 8'+eol+b'0000000000 65535 f'+end+b''.join(b'%010d 00000 n'%n+end for n in offsets)+
                    b'trailer\n<</Size 8/Root 1 0 R/Info 7 0 R/ID[<'+digit*32+b'><'+digit*32+b'>]>>\nstartxref\n'+
                    str(start).encode()+b'\n%%EOF\n')
        baseline=_embedded_payload_digest(pdf())
        self.assertEqual(_embedded_payload_digest(pdf(digit=b'2')),baseline)
        # Photoshop omits :00 in XMP at the minute boundary. The two embedded
        # exports can straddle it, shifting /Length, object offsets and startxref.
        for layout in ({},{'metadata_first':True,'eol':b'\r\n'}):
            normal=_embedded_payload_digest(pdf(**layout))
            short=pdf(minute=True,**layout)
            self.assertEqual(_embedded_payload_digest(short),normal)
            for change in ({'paint':b'0.6 g'},{'font':b'CourierXX'},{'author':b'Boris'},{'extra':b'<other/>'}):
                with self.subTest(layout=layout,change=change):
                    self.assertNotEqual(_embedded_payload_digest(pdf(minute=True,**layout,**change)),normal)
            self.assertNotEqual(_embedded_payload_digest(short.replace(b'65535 f',b'65534 f')),normal)
        for change in ({'paint':b'0.6 g'},{'font':b'CourierXX'},{'pagesize':b'601'},{'author':b'Boris'}):
            with self.subTest(change=change):self.assertNotEqual(_embedded_payload_digest(pdf(**change)),baseline)
        with self.assertRaises(ValueError):
            _embedded_payload_digest(pdf().replace(b'<xmp:ModifyDate>',b'<xmp:CreateDate>'))

    def test_pdf_marker_waits_only_for_read_access(self):
        from threading import Event
        from backend.text_object_native import _read_pdf_marker
        marker=Mock()
        stop=Event()
        marker.open.side_effect=[PermissionError(),BytesIO('{"id":"ok"}'.encode('utf-8-sig'))]
        self.assertEqual(_read_pdf_marker(marker,stop),{'id':'ok'})
        self.assertEqual(marker.open.call_count,2)
        marker.open.assert_called_with('rb')
        for payload in [b'{}'+b' '*4095,b'{bad json',b'\xff']:
            marker.open.reset_mock()
            marker.open.side_effect=[BytesIO(payload)]
            with self.assertRaises(ValueError):_read_pdf_marker(marker,stop)
            marker.open.assert_called_once_with('rb')
        marker.open.side_effect=PermissionError()
        with patch('backend.text_object_native.time.monotonic',side_effect=[0,.26]):
            with self.assertRaises(PermissionError):_read_pdf_marker(marker,stop)
        stop.set()
        marker.open.reset_mock()
        self.assertIsNone(_read_pdf_marker(marker,stop))
        marker.open.assert_not_called()

    def test_embedded_pdf_digest_is_bound_to_placement_and_holds_read_lease(self):
        for suffix,prefix in [('render','text-object-hash-'),('before','text-object-before-hash-')]:
            with self.subTest(suffix=suffix):
                self.check_pdf_lease(suffix,prefix)

    def check_pdf_lease(self,suffix,prefix):
        import os
        import time
        from tempfile import TemporaryDirectory
        from threading import Event, Thread
        from backend.text_object_native import _hash_placed_pdf
        if os.name!='nt':self.skipTest('Windows PDF file lease')
        identity={'id':'a'*32,'session':'session','operation':'set_label','token':'secret'}
        nonce='b'*32
        payload=b'%PDF-1.7\n'+b'0123456789'*30000
        with TemporaryDirectory() as temporary:
            folder=Path(temporary)
            identifier=identity['id']
            pdf=folder/f'text-object-{suffix}-{identifier}.pdf'
            pdf.write_bytes(payload)
            marker=folder/f'{prefix}request-{identifier}.json'
            marker.write_text(json.dumps({**identity,'schema':1,'nonce':nonce,'size':len(payload)}),'utf-8')
            answer=folder/f'{prefix}response-{identifier}.txt'
            stop=Event()
            worker=Thread(target=_hash_placed_pdf,args=(folder,identity,nonce,stop,suffix))
            worker.start()
            try:
                deadline=time.monotonic()+2
                while not answer.exists() and time.monotonic()<deadline:time.sleep(.005)
                self.assertEqual(answer.read_text('ascii').split('|'),[identifier,nonce,str(len(payload)),hashlib.sha256(payload).hexdigest()])
                with self.assertRaises(PermissionError):
                    with pdf.open('r+b'):pass
            finally:
                stop.set()
                worker.join(2)
            self.assertFalse(worker.is_alive())
            with pdf.open('r+b'):pass

    def test_pdf_crop_changes_page_bounds_without_changing_vector_content(self):
        from pypdf import PdfReader, PdfWriter
        from pypdf.generic import DecodedStreamObject, NameObject
        from backend.text_object_native import crop_pdf
        writer=PdfWriter()
        page=writer.add_blank_page(width=600,height=400)
        stream=DecodedStreamObject()
        paint=b'q 0 0 0 rg 40 30 10 14 re f Q'
        stream.set_data(paint)
        page[NameObject('/Contents')]=stream
        original=BytesIO()
        writer.write(original)
        canvas={'width':600,'height':400,'resolution':72}
        result=PdfReader(BytesIO(crop_pdf(original.getvalue(),[32,330,75,379],canvas))).pages[0]
        self.assertEqual(list(result.mediabox),[0,0,43,49])
        self.assertEqual(list(result.cropbox),[0,0,43,49])
        commands=result.get_contents().operations
        self.assertIn(([1,0,0,1,-32,-21],b'cm'),commands)
        self.assertIn(([40,30,10,14],b're'),commands)

    def test_workspace_crop_restores_source_coordinates_and_rejects_wrong_page(self):
        from pypdf import PdfReader, PdfWriter
        from pypdf.generic import DecodedStreamObject, NameObject
        from backend.text_object_native import crop_pdf
        writer=PdfWriter()
        page=writer.add_blank_page(width=600,height=400)
        stream=DecodedStreamObject()
        stream.set_data(b'q 0 0 0 rg 40 30 10 14 re f Q')
        page[NameObject('/Contents')]=stream
        original=BytesIO()
        writer.write(original)
        canvas={'width':1000,'height':800,'resolution':300}
        # Half-scale scratch text in a 600 x 400 px, 72 ppi working document.
        bounds=[20,500,120,750]
        result=PdfReader(BytesIO(crop_pdf(original.getvalue(),bounds,canvas,[600,400,72]))).pages[0]
        self.assertEqual(list(result.mediabox),[0,0,24,60])
        commands=result.get_contents().operations
        self.assertIn(([.48,0,0,.48,-4.8,-12],b'cm'),commands)
        self.assertIn(([40,30,10,14],b're'),commands)
        for workspace in ([1,2],[601,400,72],[600,400,0],[600,400,True],[600,400,float('nan')]):
            with self.assertRaises(ValueError):crop_pdf(original.getvalue(),bounds,canvas,workspace)

    def test_translated_double_size_point_and_paragraph_frames(self):
        from backend.text_tools import object_text_geometry
        canvas={'width':600,'height':400,'resolution':300}
        frame=[100,120,1300,120,1300,920,100,920]
        doc=[1600,1200]
        style={'size':'12','color':'#AA20FF'}
        raw={'textClickPoint':{'horizontal':{'_unit':'percentUnit','_value':25},
                               'vertical':{'_unit':'percentUnit','_value':50}},
             'textShape':[{'char':{'_value':'paint'}}]}
        size,point=object_text_geometry(raw,canvas,frame,doc,style)
        self.assertIsNone(size)
        self.assertFalse(point['wrap'])
        self.assertAlmostEqual(point['box'][0]*doc[0],400)
        self.assertAlmostEqual(point['box'][1]*doc[1],420)
        self.assertAlmostEqual(point['em']*doc[1],100)
        self.assertEqual(point['color'],[170,32,255])
        # Photoshop stores raw textShape[0].bounds in points: 2.4,4.8,50.4,24.0 pt @ 300 PPI = 10,20,210,100 px.
        raw['textShape'][0]={'char':{'_value':'box'},'bounds':{'left':2.4,'top':4.8,'right':50.4,'bottom':24.0}}
        size,paragraph=object_text_geometry(raw,canvas,frame,doc,style)
        self.assertTrue(paragraph['wrap'])
        self.assertAlmostEqual(size[0],48.0)
        self.assertAlmostEqual(size[1],19.2)
        self.assertAlmostEqual(paragraph['box'][0]*doc[0],420)
        self.assertAlmostEqual((paragraph['box'][2]-paragraph['box'][0])*doc[0],400)
        self.assertAlmostEqual(paragraph['em']*doc[1],100)
        crop=[120,160,360,320]
        cropped_frame=[340,440,820,440,820,760,340,760]
        self.assertEqual(object_text_geometry(raw,canvas,cropped_frame,doc,style,crop),(size,paragraph))
        self.assertIsNone(object_text_geometry(raw,canvas,[100,120,1300,121,1300,920,100,920],doc,style))

    def test_tags_mode_rejects_zero_width_only_cells(self):
        model={'schema':3,'canvas':{'width':200,'height':100,'resolution':72,'mode':'RGB','depth':8,
               'profile':'sRGB IEC61966-2.1'},'table':[['\u200b\ufeff','  ']],'style':{'mode':'tags'}}
        with self.assertRaisesRegex(ValueError,'标签文字'):
            text_object.source(model)

    def test_render_bounds_include_origin_and_reject_invalid_pages(self):
        raw=text_object.write('',SOURCE)
        doc=minidom.parseString(raw)
        node=doc.createElementNS(text_object.NAMESPACE,'pxText:pageBounds')
        doc.getElementsByTagNameNS(text_list.RDF,'Description')[0].appendChild(node)
        node.setAttribute('xmlns:pxText',text_object.NAMESPACE)
        self.assertIsNone(text_object.render_bounds(raw,SOURCE['canvas']))
        node.appendChild(doc.createTextNode('[12,25,400,380]'))
        self.assertEqual(text_object.render_bounds(doc.toxml(),SOURCE['canvas']),[12,25,400,380])
        for value in ('[240,0,200,9]','[0,0,601,10]','[0,0,100,2.5]','[true,0,100,30]'):
            node.firstChild.data=value
            with self.subTest(value=value),self.assertRaises(ValueError):
                text_object.render_bounds(doc.toxml(),SOURCE['canvas'])

    def test_resolved_font_metadata_validates_utf16_ranges(self):
        raw=text_object.write('',SOURCE);doc=minidom.parseString(raw)
        node=doc.createElementNS(text_object.NAMESPACE,'pxText:fontFallbacks')
        node.setAttribute('xmlns:pxText',text_object.NAMESPACE)
        doc.getElementsByTagNameNS(text_list.RDF,'Description')[0].appendChild(node)
        text=SOURCE['layer']['text']['textKey']
        self.assertEqual(text_object.font_fallbacks(raw,text),[])
        node.appendChild(doc.createTextNode('[[1,3,"MicrosoftYaHei"]]'))
        self.assertEqual(text_object.font_fallbacks(doc.toxml(),text),[[1,3,'MicrosoftYaHei']])
        for value in ('[[1,999,"Wrong"]]','[[1,3,"Alpha"],[2,4,"Beta"]]','[[0,2,true]]'):
            node.firstChild.data=value
            with self.subTest(value=value),self.assertRaises(ValueError):text_object.font_fallbacks(doc.toxml(),text)

    def test_table_source_round_trip_and_cell_bounds(self):
        model={'schema':3,'canvas':SOURCE['canvas'],'table':[['项目','单价'],['A&B','']]}
        self.assertEqual(text_object.read(text_object.write('',model)),model)
        for align in ('center','right'):
            styled={**model,'align':align}
            self.assertEqual(text_object.read(text_object.write('',styled)),styled)
        style={'mode':'tags','weights':[2,1],'alignments':['inherit','right'],'fill':[12,130,255],
               'alternate_fill':[8,15,31],'padding':7,'radius':16}
        styled={**model,'style':style}
        self.assertEqual(text_object.read(text_object.write('',styled)),styled)
        for update in ({'weights':[1]},{'alignments':['left',False]},{'weights':[0,1]},{'fill':[1,2,256]},
                       {'alternate_fill':[2,4,True]},{'padding':-1},{'radius':-1},{'mode':'freeform'}):
            with self.subTest(update=update),self.assertRaises(ValueError):
                text_object.source({**model,'style':{**style,**update}})
        multiline={**model,'table':[['甲\n\n乙','\n尾\n']]}
        self.assertEqual(text_object.read(text_object.write('',multiline)),multiline)
        for cells in ([],[[]],[['a'],[]],[['x']*13],[['']]*25,[['a\rb']],[['a\tb']],[['a'*129]],[[False]]):
            with self.subTest(cells=cells), self.assertRaises(ValueError):
                text_object.source({**model,'table':cells})
        for position in ([0,1],[.34,.82]):
            self.assertEqual(text_object.table_position(position),position)
        for position in ([0],[.5,True],[-.1,0],[0,1.001],[float('nan'),0]):
            with self.subTest(position=position),self.assertRaises(ValueError):
                text_object.table_position(position)
        for layout in ({},{'width':0},{'height':10.2},{'align':'justify'},{'other':10}):
            with self.subTest(layout=layout),self.assertRaises(ValueError):
                text_object.table_layout(layout)

    def test_single_packet_roundtrip_preserves_full_styles_list_data_and_foreign_metadata(self):
        value=copy.deepcopy(SOURCE);value['layer']['xmp']=text_list.write(FOREIGN,OPTIONS)
        raw=text_object.write(FOREIGN,value);self.assertEqual(text_object.read(raw),value)
        old=minidom.parseString(FOREIGN).getElementsByTagNameNS(text_list.RDF,'Description')[0].toxml()
        self.assertEqual(minidom.parseString(raw).getElementsByTagNameNS(text_list.RDF,'Description')[0].toxml(),old)
        value['layer']['text']['textKey']='新😀文\rItem';self.assertEqual(text_object.read(text_object.write(raw,value)),value)

    def test_corrupt_unsupported_unsafe_and_oversized_sources_are_rejected(self):
        raw=text_object.write('',SOURCE)
        for bad in ('',raw.replace('MicrosoftYaHei','ArialMT'),raw.replace('&quot;schema&quot;:1','&quot;schema&quot;:2'),raw+'x','<!DOCTYPE x [<!ENTITY e "x">]>'+raw):
            with self.subTest(raw=bad[:30]):
                with self.assertRaises(ValueError):text_object.read(bad)
        for key,value in [('schema',True),('canvas',{}),('layer',{})]:
            changed=copy.deepcopy(SOURCE);changed[key]=value
            with self.assertRaises(ValueError):text_object.write('',changed)
        for key,value in [('__proto__',{}),('_path','C:/private'),('size',float('nan')),('large','a'*text_object.MAX_SOURCE)]:
            changed=copy.deepcopy(SOURCE);changed['layer']['text'][key]=value
            with self.assertRaises(ValueError):text_object.write('',changed)

    def test_utf16_range_boundaries_and_duplicate_packets(self):
        raw=text_object.write('',SOURCE);doc=minidom.parseString(raw)
        root=doc.getElementsByTagNameNS(text_list.RDF,'RDF')[0];root.appendChild(root.firstChild.cloneNode(True))
        with self.assertRaises(ValueError):text_object.read(doc.toxml())
        changed=copy.deepcopy(SOURCE);changed['layer']['text']['textStyleRange'][0]['to']=999
        with self.assertRaises(ValueError):text_object.source(changed)

    def test_embedded_vector_checksum_matches_standard_sha256_for_binary_and_padding_boundaries(self):
        root=Path(__file__).resolve().parents[1];code=(root/'jsx/text_object_sha256.jsx').read_text('utf-8')
        samples=[b'',b'abc',b'a'*55,b'a'*56,bytes(range(256))*5]
        runner=code+';const a=JSON.parse(require("fs").readFileSync(0,"utf8"));process.stdout.write(JSON.stringify(a.map(v=>sha256(String.fromCharCode(...v)))));'
        actual=json.loads(subprocess.run(['node','-e',runner],input=json.dumps([list(v) for v in samples]),text=True,capture_output=True,check=True).stdout)
        self.assertEqual(actual,[hashlib.sha256(v).hexdigest() for v in samples])


class TextObjectFlowTests(unittest.IsolatedAsyncioTestCase):
    async def test_schema_two_list_reuses_measurement_only_on_explicit_update(self):
        from backend.text_tools import TextTools
        from backend.text_plan import compute
        legacy=copy.deepcopy(SOURCE)
        legacy.update(schema=2,renderer='list-v1')
        raw=legacy['layer']['text']
        raw['textKey']='1.\tItem'
        raw['textStyleRange'][0]['to']=len(raw['textKey'])+1
        raw['paragraphStyleRange'][0]['to']=len(raw['textKey'])+1
        legacy['layer']['xmp']=text_list.write(FOREIGN,OPTIONS)
        xml=text_object.write('',legacy).replace('</rdf:Description>','<pxText:render xmlns:pxText="'+text_object.NAMESPACE+'">'+'a'*64+'</pxText:render></rdf:Description>')
        target={'session':'s','document_id':1,'active_layer_id':2,'layer_ids':[2]}
        bridge=SimpleNamespace(transport=SimpleNamespace(call=Mock(return_value={'session':'s','text':{'target':target,'revision':'r','name':'Old list','object_xmp':xml}})),
                               execute_text_object=AsyncMock(return_value={'message':'done'}),busy=False,layer_context={})
        app=SimpleNamespace(operation_lock=asyncio.Lock(),desktop=SimpleNamespace(focus_search_result=Mock()),broadcast=AsyncMock(),bridge=bridge)
        tools=TextTools(app);tools.available=Mock()
        public=await tools.read({})
        self.assertTrue(public['vector_object'])
        bridge.execute_text_object.assert_not_called()
        with patch('backend.text_tools.evaluate',side_effect=compute):
            await tools.write({'revision':'r','draft':'1.\tNew body'})
        params=bridge.execute_text_object.call_args.args[1]
        self.assertEqual(params['object_source'],legacy)
        self.assertEqual(params['object_render'],'a'*64)
        self.assertNotIn('list_layout',params)
        self.assertEqual(params['list_xmp'],params['object_source']['layer']['xmp'])
        self.assertEqual(text_list.read(params['list_xmp']),OPTIONS)
        self.assertEqual(text_object.read(xml),legacy)

    async def test_saved_table_placement_is_relative_to_the_document(self):
        from backend.text_tools import TextTools
        target={'session':'s','document_id':1,'active_layer_id':2,'layer_ids':[2]}
        xml=text_object.write('',{'schema':3,'canvas':SOURCE['canvas'],'table':[['项目','价格']]})
        xml=xml.replace('</rdf:Description>',f'<pxText:render xmlns:pxText="{text_object.NAMESPACE}">{"a"*64}</pxText:render></rdf:Description>')
        snapshot={'target':target,'revision':'r','name':'Table','object_xmp':xml,'object_canvas_size':[800,400],
                  'object_frame':[120,100,520,100,520,260,120,260]}
        app=SimpleNamespace(bridge=SimpleNamespace(transport=SimpleNamespace(call=Mock(return_value={'session':'s','text':snapshot}))))
        tools=TextTools(app);tools.available=Mock()
        self.assertEqual((await tools.read({}))['table_frame'],[.15,.25,.65,.65])
        snapshot['object_frame'][3]=120
        self.assertNotIn('table_frame',await tools.read({}))

    async def test_object_read_is_private_and_write_uses_one_reserved_native_task(self):
        from backend.text_tools import TextTools
        from backend.text_plan import compute
        target={'session':'s','document_id':1,'active_layer_id':2,'layer_ids':[2]}
        xml=text_object.write('',SOURCE).replace('</rdf:Description>','<pxText:render xmlns:pxText="'+text_object.NAMESPACE+'">'+'a'*64+'</pxText:render></rdf:Description>')
        app=SimpleNamespace(operation_lock=asyncio.Lock(),desktop=SimpleNamespace(focus_search_result=Mock()),broadcast=AsyncMock(),
            bridge=SimpleNamespace(transport=SimpleNamespace(call=Mock(return_value={'session':'s','text':{'target':target,'revision':'r','name':'Object','object_xmp':xml}})),execute_text_object=AsyncMock(return_value={'message':'done'}),execute_text=AsyncMock(),busy=False,layer_context={}))
        tools=TextTools(app);tools.available=Mock();public=await tools.read({})
        self.assertTrue(public['vector_object']);self.assertEqual(public['text'],SOURCE['layer']['text']['textKey'])
        for key in ('object_source','object_xmp','list_xmp','object_render'):self.assertNotIn(key,public)
        with patch('backend.text_tools.evaluate',side_effect=compute):
            await tools.write({'revision':'r','draft':public['text']+'!'})
        app.bridge.execute_text_object.assert_awaited_once();app.bridge.execute_text.assert_not_called()
        self.assertEqual(app.bridge.execute_text_object.call_args.args[1]['object_source'],SOURCE)
        with self.assertRaises(ValueError):await tools.write({'revision':'r','draft':'again'})

    async def test_generate_consumes_only_current_replace_preview_and_preserves_menu_guard(self):
        from backend.text_tools import TextTools
        from backend.text_plan import compute
        target={'session':'s','document_id':1,'active_layer_id':2,'layer_ids':[2]}
        app=SimpleNamespace(operation_lock=asyncio.Lock(),desktop=SimpleNamespace(focus_search_result=Mock()),broadcast=AsyncMock(),bridge=SimpleNamespace(execute_text_object=AsyncMock(return_value={'message':'done'}),busy=False,layer_context={}))
        tools=TextTools(app);tools.available=Mock();tools.snapshot={'target':target,'revision':'r','text':'one'}
        with patch('backend.text_tools.evaluate',side_effect=compute):preview=await tools.preview({'revision':'r','draft':'two','operation':'edit'})
        with self.assertRaises(ValueError):await tools.vector({'revision':'r','plan_id':'stale'})
        guard=AsyncMock()
        with patch('backend.text_object_render.edge_path',side_effect=AssertionError('Native text must not require Edge')):
            await tools.vector({'revision':'r','plan_id':preview['plan_id']},menu_guard=guard)
        guard.assert_awaited_once();app.desktop.focus_search_result.assert_called_once_with(keep_menu=True)
        app.bridge.execute_text_object.assert_awaited_once();self.assertEqual(app.bridge.execute_text_object.call_args.args[1]['value'],'two')

class InlineNativePdfTests(unittest.TestCase):
    def test_one_call_crops_and_leases_current_and_original_pdfs_until_com_exits(self):
        import hashlib
        import tempfile
        import time
        from io import BytesIO
        from unittest.mock import Mock, patch
        from pypdf import PdfReader, PdfWriter
        from backend import text_object
        from backend.text_object_native import invoke

        model=SOURCE
        canvas=model['canvas']
        scale=72/canvas['resolution']
        document=PdfWriter()
        document.add_blank_page(canvas['width']*scale,canvas['height']*scale)
        output=BytesIO()
        document.write(output)
        data=output.getvalue()
        identity={'id':'6'*32,'session':'session','operation':'set_label','token':'token'}
        args={**identity,'command':'text.object'}
        before=hashlib.sha256(data).hexdigest()
        crop=[4,5,44,55]
        for expected in (before,'f'*64):
            with self.subTest(original_matches=expected==before), tempfile.TemporaryDirectory() as temporary:
                folder=Path(temporary)
                pdf=folder/('text-object-'+identity['id']+'.pdf')
                original=folder/('text-object-before-'+identity['id']+'.pdf')
                prepared={**identity,'phase':'prepared','prepared':{'before_render':expected}}
                def run(script):
                    payload,_=json.JSONDecoder().raw_decode(script.split('var request=',1)[1])
                    self.assertEqual(payload['render_stage'],'inline')
                    nonce=payload['native_hash_nonce']
                    self.assertRegex(nonce,r'^[a-f0-9]{32}$')
                    pdf.write_bytes(data);original.write_bytes(data)
                    marker=folder/('text-object-crop-request-'+identity['id']+'.json')
                    reply=folder/('text-object-crop-response-'+identity['id']+'.txt')
                    temporary_marker=marker.with_suffix('.tmp')
                    temporary_marker.write_text(json.dumps({**identity,'schema':1,'nonce':nonce,
                        'size':len(data),'bounds':crop}),'ascii')
                    temporary_marker.rename(marker)
                    deadline=time.monotonic()+2
                    while not reply.is_file() and time.monotonic()<deadline:
                        time.sleep(.01)
                    fields=reply.read_text('ascii').split('|')
                    self.assertEqual(fields[:3],[identity['id'],nonce,str(len(data))])
                    if expected!=before:
                        self.assertEqual(fields[3:],['failed'])
                        self.assertEqual(pdf.read_bytes(),data)
                        return 'preflight rejected'
                    result=pdf.read_bytes()
                    self.assertEqual(int(fields[3]),len(result))
                    self.assertEqual(fields[4],hashlib.sha256(result).hexdigest())
                    self.assertEqual(fields[5],before)
                    self.assertNotEqual(result,data)
                    page=PdfReader(BytesIO(result),strict=True).pages[0]
                    self.assertAlmostEqual(float(page.mediabox.width),40*scale)
                    self.assertAlmostEqual(float(page.mediabox.height),50*scale)
                    for leased in (pdf,original):
                        with self.assertRaises(PermissionError):leased.open('wb')
                    return 'placed'

                application=Mock()
                application.DoJavaScript.side_effect=run
                with patch.dict('os.environ',{'PX_MENU_NATIVE_PDF_INLINE_TRIAL':'1'}):
                    terminal=invoke(application,folder,args,prepared,model,text_object.write('',model))
                application.DoJavaScript.assert_called_once()
                self.assertEqual(terminal,'placed' if expected==before else 'preflight rejected')
                for leased in (pdf,original):
                    with leased.open('ab'):
                        pass

    def test_no_replay_when_a_single_com_invocation_loses_its_reply(self):
        import tempfile
        from unittest.mock import Mock, patch
        from backend import text_object
        from backend.text_object_native import invoke

        identity={'id':'7'*32,'session':'session','operation':'set_label','token':'token'}
        prepared={**identity,'phase':'prepared','prepared':{}}
        application=Mock()
        application.DoJavaScript.side_effect=RuntimeError('unknown COM exit')
        with tempfile.TemporaryDirectory() as temporary, patch.dict('os.environ',{'PX_MENU_NATIVE_PDF_INLINE_TRIAL':'1'}):
            folder=Path(temporary)
            with self.assertRaisesRegex(RuntimeError,'unknown COM exit'):
                invoke(application,folder,{**identity,'command':'text.object'},prepared,SOURCE,text_object.write('',SOURCE))
            self.assertEqual(list(folder.iterdir()),[])
        application.DoJavaScript.assert_called_once()

    def test_wave_two_pipeline_keeps_external_outputs_and_the_legacy_fixture_on_their_own_routes(self):
        from contextlib import nullcontext
        import tempfile
        from backend.text_object_native import invoke

        identity={'id':'8'*32,'session':'session','operation':'set_label','token':'token'}
        request={**identity,'command':'text.object'}
        switches={'PX_MENU_NATIVE_PDF_INLINE_TRIAL':'1','PX_MENU_LIST_V1_NATIVE_TRIAL':'1',
                  'PX_MENU_DIRECTWRITE_POINT_TRIAL':'1','PX_MENU_DIRECTWRITE_TABLE_TRIAL':'1'}
        table={'schema':3,'canvas':SOURCE['canvas'],'table':[['表头','正文']]}
        cases=(
            ('external-point-or-legacy-reflow',SOURCE,{'external_text_bounds':[0,0,600,400]},None),
            ('external-table',table,{'external_table':True},None),
            ('legacy-fixture',SOURCE,{'legacy_vector_trial':True},'prepare'),
            ('usual-native-export',SOURCE,{},'prepare'),
        )
        for name,model,route,stage in cases:
            with self.subTest(name=name), tempfile.TemporaryDirectory() as temporary:
                folder=Path(temporary)
                pdf=folder/('text-object-'+identity['id']+'.pdf')
                if stage is None:
                    pdf.write_bytes(b'%PDF-file')
                prepared={**identity,'phase':'prepared','prepared':route}
                application=Mock()
                def run(script):
                    payload,_=json.JSONDecoder().raw_decode(script.split('var request=',1)[1])
                    self.assertEqual(payload.get('render_stage'),stage)
                    if stage is None:
                        self.assertEqual(payload['prepared']['vector_pdf_sha256'],'a'*64)
                        self.assertRegex(payload['native_hash_nonce'],r'^[a-f0-9]{32}$')
                    return json.dumps({**identity,'schema':1,'phase':'failed','not_executed':True})
                application.DoJavaScript.side_effect=run
                enabled={**switches,'PX_MENU_NATIVE_PDF_INLINE_TRIAL':'0'} if name=='usual-native-export' else switches
                with patch.dict('os.environ',enabled), \
                     patch('backend.text_object_native.locked_pdf_digest',return_value='a'*64), \
                     patch('backend.text_object_native.hash_worker',return_value=nullcontext()), \
                     patch('backend.text_object_native.crop_worker') as crop:
                    result=invoke(application,folder,request,prepared,model,text_object.write('',model))
                self.assertTrue(json.loads(result)['not_executed'])
                crop.assert_not_called()
                application.DoJavaScript.assert_called_once()
