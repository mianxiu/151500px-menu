"""Fixed text-object acceptance inside the service COM apartment, never file-open scripts."""
import asyncio
import hashlib
import json
import math
import re
import tempfile
import uuid
from pathlib import Path
from . import text_canvas, text_object
from .paths import ROOT
from .text_plan import compute
from .settings import atomic_json

def fixture_densities(profile):
    return (72,300,150) if profile=='text-object-reuse' else (72,300)


FIXTURE_LAYER_STATE='''
function fixtureLayers(root){
    var rows=[];
    function walk(group,parent){for(var i=0;i<group.layers.length;i++){
        var l=group.layers[i],isGroup=l.typename==='LayerSet';
        rows.push([l.id,parent,l.visible,isGroup?'group':String(l.kind),
            !isGroup&&l.kind===LayerKind.TEXT?l.textItem.contents:null]);
        if(isGroup)walk(l,l.id);
    }}
    walk(root,0);return encode(rows);
}
function fixtureState(d){
    var s=stringIDToTypeID,r=new ActionReference(),selection=s('targetLayersIDs'),ids=[];
    r.putProperty(s('property'),selection);r.putEnumerated(s('document'),s('ordinal'),s('targetEnum'));
    var selected=executeActionGet(r).getList(selection);
    for(var i=0;i<selected.count;i++)ids.push(selected.getReference(i).getIdentifier());
    r=new ActionReference();r.putEnumerated(s('historyState'),s('ordinal'),s('targetEnum'));
    return {saved:d.saved,layer:d.activeLayer.id,selected:ids,history:executeActionGet(r).getInteger(s('ID')),
        history_count:d.historyStates.length,layers:fixtureLayers(d)};
}
'''

def object_frame(snapshot):
    frame=snapshot.get('object_frame')
    if not isinstance(frame,list) or len(frame)!=8 or any(type(value) not in (float,int) or not math.isfinite(value) for value in frame):
        raise RuntimeError('文字对象的实际置入四角无效')
    return frame


def check_frame(actual,expected):
    if any(abs(value-wanted)>.02 for value,wanted in zip(actual,expected)):
        raise RuntimeError('文字对象置入位置不一致：'+json.dumps({'actual':actual,'expected':expected}))


def source_frame(snapshot):
    frame=object_frame(snapshot)
    xml=snapshot['object_xmp']
    canvas=text_object.read(xml)['canvas']
    bounds=text_object.render_bounds(xml,canvas)
    if bounds is None:return frame
    left,top,right,bottom=bounds
    result=[]
    for x,y in ((0,0),(canvas['width'],0),(canvas['width'],canvas['height']),(0,canvas['height'])):
        horizontal=(x-left)/(right-left)
        vertical=(y-top)/(bottom-top)
        result.extend(frame[axis]+horizontal*(frame[axis+2]-frame[axis])+vertical*(frame[axis+6]-frame[axis]) for axis in (0,1))
    return result


def owned_document(doc_id,names):
    name_changed='&&'.join('app.activeDocument.name!=='+json.dumps(name) for name in names)
    return (f'if(!app.documents.length||app.activeDocument.id!=={doc_id}||({name_changed}))'
            "throw Error('Owned fixture target changed');var d=app.activeDocument;")


def undo_fixture(owned, baseline, placed_layer):
    return owned+FIXTURE_LAYER_STATE+f'''
        var before={json.dumps(baseline)},current=fixtureState(d);
        if(current.layer!=={placed_layer}||current.history_count!==before.history_count+1||current.saved||
            d.activeHistoryState.name!=='Vector text object')throw Error('Vector placement did not create exactly one owned history step');
        executeAction(stringIDToTypeID('undoEvent'),new ActionDescriptor(),DialogModes.NO);
        var restored=fixtureState(d);
        if(encode(restored)!==encode(before))throw Error('Native undo did not restore the baseline: '+encode({{
            history:restored.history,layer:restored.layer,selected:restored.selected,saved:restored.saved,
            layers_restored:restored.layers===before.layers}}));
        return {{one_undo:true,history:restored.history,original_selection_restored:true,
            original_saved_restored:true,restored_saved:restored.saved}};
    '''


def native_test_files(run):
    root=Path(tempfile.gettempdir()).resolve()
    longest=root/'pmt-12345678'/f'151500px text acceptance {run} 300.psd'
    if len(str(longest))>240:
        raise RuntimeError('Photoshop 原生验收需要较短的 Windows 临时目录')
    return Path(tempfile.mkdtemp(prefix='pmt-',dir=root))


def compile_rejection(record):
    """A returned top-level parser error cannot have entered this fixed wrapper."""
    script=record.get('script','');identity=record.get('id','');error=record.get('error','')
    if (record.get('phase')!='unknown' or not isinstance(script,str) or not re.fullmatch('[a-f0-9]{32}',identity) or
            hashlib.sha256(script.encode()).hexdigest()!=record.get('sha256') or
            not script.startswith('(function(){') or not script.endswith(')()') or
            ('try{return encode({id:'+json.dumps(identity)+',ok:true') not in script or
            ('catch(e){return encode({id:'+json.dumps(identity)+',ok:false') not in script or
            re.search(r'\b(?:eval|Function)\s*\(',script) or
            not re.search(r'Adobe Photoshop.*Error 25: Expected:',error,re.S)):
        return None
    return {'phase':'not-started','previous_phase':'unknown',
        'execution_exit':{'id':identity,'sha256':record['sha256'],'engine':'photoshop-top-level-parser',
                          'not_started':True,'exited':True,'error':error}}


async def native(test,code):
    bridge=test.app.bridge
    source=(ROOT/'jsx/text_object.jsx').read_text('utf-8')
    encoder=source[source.index('    function encode(v)'):source.index('    function name(id)')]
    if test.report.get('cleanup_phase')=='running':
        test.focus_check()
        if test.stop_requested:raise RuntimeError('已停止尚未执行的原生收尾')
    else:test.check()
    if bridge.busy or bridge.transport.pending.value or bridge.transport.pending.error:
        raise RuntimeError('原请求仍待核对，未执行原生验收步骤')
    identity=uuid.uuid4().hex
    script='(function(){'+encoder+'try{return encode({id:'+json.dumps(identity)+',ok:true,result:(function(){'+code+'})()});}catch(e){return encode({id:'+json.dumps(identity)+',ok:false,error:String(e),line:e.line||0});}})()'
    record={'id':identity,'phase':'submitted','script':script,'sha256':hashlib.sha256(script.encode()).hexdigest()}
    test.report['native_request']=record
    test.report.setdefault('native_requests',[]).append(record)
    try:await test.save()
    except Exception as error:
        record.update(phase='not-started',preflight_error=repr(error),execution_exit={'id':identity,'sha256':record['sha256'],'engine':'backend-preflight','not_started':True,'exited':True})
        try:
            await asyncio.to_thread(atomic_json,test.folder/(test.report['run_id']+'.json'),test.report)
            await asyncio.to_thread(atomic_json,test.folder/'latest.json',test.report)
        except Exception:
            record['phase']='unknown'
            raise
        raise
    try:
        value=await asyncio.get_running_loop().run_in_executor(bridge.executor,lambda:bridge._application().DoJavaScript(script))
        record['raw_response']=value
        value=json.loads(value)
        if value.get('id')!=identity:raise RuntimeError('原生验收返回身份不一致')
    except Exception as error:
        record.update(phase='unknown',error=repr(error))
        proof=compile_rejection(record)
        if proof:record.update(proof)
        await test.save()
        raise
    record.update(phase='returned',response=value)
    await test.save()
    if value.get('ok') is not True:raise RuntimeError(value.get('error','原生验收失败'))
    return value['result']


async def run(test):
    if test.report.get('profile','').startswith('text-object-list-v1-'):
        from .text_list_migration_acceptance import run as run_migration
        return await run_migration(test)
    bridge=test.app.bridge
    in_place=test.report.get('profile')=='text-object-in-place'
    files=native_test_files(test.report['run_id'])
    test.report['native_test_files']=str(files)
    async def read():
        test.check()
        return (await test.test_read(text_inspect=True))['text']

    async def place(snapshot,params,*,fixture_name=None):
        params={'revision':snapshot['revision'],**params}
        if 'object_xmp' in snapshot:
            xmp=snapshot['object_xmp']
            params.update(object_source=text_object.read(xmp),object_render=text_object.render_hash(xmp))
        target=snapshot['target']
        def verify_fixture():
            test.check()
            if (target['document_id']!=test.report['text_fixture']['document_id'] or
                    target['session']!=test.report['versions']['session']):
                raise RuntimeError('隔离文字目标或 Photoshop 会话已变化')
        value=await bridge.execute_text_object(target,params,before_dispatch=test.before_dispatch,_fixture_guard=verify_fixture,
                                               **({'in_place_fixture':fixture_name} if fixture_name else {}))
        receipt=json.loads(value['result'])
        if receipt.get('verified') is not True:raise RuntimeError('文字对象生成核验失败')
        return value,receipt

    async def write(snapshot,draft,style=None):
        model=text_object.read(snapshot['object_xmp']) if 'object_xmp' in snapshot else None
        original=model['layer']['text']['textKey'] if model else snapshot['text']
        plan=compute(original,{'revision':snapshot['revision'],'draft':draft,'operation':'edit'})
        params={k:plan[k] for k in ('value','origins','count')}
        if style:params['typography']=style
        value,receipt=await place(snapshot,params,fixture_name=name if in_place else None)
        if (receipt.get('source_workspace')!='external' or in_place) and (
                receipt.get('source_workspace')!='in-place' or not receipt.get('retained_history_count')):
            raise RuntimeError('原位导出或历史凭据缺失')
        return value

    async def check_history(owned,full,from_canvas):
        # Build actual redo / full histories only inside the owned document.
        # Never change the user's history preference to force a boundary.
        setup=owned+FIXTURE_LAYER_STATE+'''
            var limit=app.preferences.numberOfHistoryStates;
            if(limit<12||limit>150)throw Error('Fixture requires 12 to 150 history states');
            var layer=d.artLayers['''+('d.artLayers.length-1' if from_canvas else '0')+'''];
            d.activeLayer=layer;
            if(layer.kind!==LayerKind.'''+('NORMAL' if from_canvas else 'TEXT')+''')throw Error('Wrong fixture anchor');
            layer.name='History anchor';
        '''+('''
            for(var i=0;i<limit+1;i++)layer.name='Full '+i;
            if(d.historyStates.length<limit)throw Error('History not full');
        ''' if full else '''
            var previous=d.activeHistoryState;
            layer.name='Future step';
            d.activeHistoryState=previous;
            if(d.activeHistoryState.name!==previous.name||d.activeLayer.name!=='History anchor'||
               d.historyStates.length>=limit)throw Error('Redo setup failed');
        ''')+'''
            return fixtureState(d);
        '''
        case='text-object-'+('full' if full else 'redo')
        before=await test.step(case+'-baseline',lambda:native(test,setup))
        snap=(await test.test_read(text_inspect=True,text_fast=True,new_text=True))['text'] if from_canvas else await read()
        if snap['target']['active_layer_id']!=before['layer'] or bool(snap.get('new_text'))!=from_canvas:
            raise RuntimeError('文字历史验收目标不一致')
        # Omega requires the Photoshop renderer. Exercise normal routing.
        draft='Vector Ω 中文'
        plan=compute('' if from_canvas else snap['text'],{'revision':snap['revision'],'draft':draft,'operation':'edit'})
        params={k:plan[k] for k in ('value','origins','count')}
        if from_canvas:
            params.update(new_text=True,position=[.15,.3])
            if full:params['box_size']=[1000,600]
        async def create():
            _,receipt=await place(snap,params)
            return receipt
        placed=await test.step(case+'-create',create)
        latest=await read()
        saved=text_object.read(latest['object_xmp'])['layer']['text']
        if (placed.get('source_workspace')!='in-place' or placed.get('source_history')!='single-step' or
                latest['target']['active_layer_id']!=placed['layer_id'] or
                saved['textKey']!=draft or saved['textShape'][0]['char']['_value']!=('box' if dpi==300 else 'paint')):
            raise RuntimeError('原位新建文字或随层文字源核验失败')
        await undo_placement(owned,case,before,placed)

    async def undo_placement(owned,case,before,placed,split=False):
        title='拆成多个文字对象' if split else 'Vector text object'
        await test.step(case+'-undo',lambda:native(test,owned+FIXTURE_LAYER_STATE+f'''
            var before={json.dumps(before)},current=fixtureState(d);
            if(current.layer!=={placed['layer_id']}||current.history_count!=={placed['retained_history_count']}+1||
               d.activeHistoryState.name!=={json.dumps(title)})throw Error('Unexpected vector history');
            executeAction(stringIDToTypeID('undoEvent'),new ActionDescriptor(),DialogModes.NO);
            var restored=fixtureState(d),redo=false;
            before.history_count={placed['retained_history_count']};
            if(restored.history_count===current.history_count){{
                // Some hosts keep the just-undone placement as the last redo.
                var s=stringIDToTypeID,ref=new ActionReference();
                ref.putIndex(s('historyState'),restored.history_count);
                if(executeActionGet(ref).getInteger(s('ID'))!==current.history)
                    throw Error('Unexpected redo after vector undo');
                redo=true;before.history_count++;
            }}
            if(encode(before)!==encode(restored))throw Error('Undo did not restore fixture: '+encode(restored));
            return {{one_undo:true,history:restored.history,own_redo:redo,original_selection_restored:true}};
        '''))

    async def check_reuse(owned,dpi):
        draft='Alpha Ω 中文\rSecond line'
        if dpi==150:
            # Reopen a vector made with the canvas template's pixel-based styles.
            first=(await test.test_read(text_inspect=True,text_fast=True,new_text=True))['text']
            plan=compute('',{'revision':first['revision'],'draft':draft,'operation':'edit'})
            params={k:plan[k] for k in ('value','origins','count')}
            params.update(new_text=True,position=[.15,.25],box_size=[900,640])
            async def create():
                _,receipt=await place(first,params)
                return receipt
            await test.step('text-reuse-fixture',create)
        else:
            first=await read()
            await test.step('text-reuse-fixture',lambda:write(first,draft))
        created=await read()
        layer=created['target']['active_layer_id']
        # Exercise a moved object whose current canvas has a different size
        # and density. Only this named test document is ever resized.
        setup=owned+FIXTURE_LAYER_STATE+f'''
            if(d.activeLayer.id!=={layer}||d.activeLayer.kind!==LayerKind.SMARTOBJECT)throw Error('Fixture changed');
            var limit=app.preferences.numberOfHistoryStates;
            if(limit<15||limit>150)throw Error('Unexpected history capacity');
        '''+('''
            d.resizeCanvas(UnitValue(1100,'px'),UnitValue(950,'px'),AnchorPosition.TOPLEFT);
            d.resizeImage(undefined,undefined,150,ResampleMethod.NONE);
            for(var j=0;j<limit+1;j++)d.activeLayer.name='History '+j;
            if(d.width.as('px')!==1100||d.historyStates.length<limit||d.resolution!==150)throw Error('Full history fixture');
        ''' if dpi==300 else '''
            d.activeLayer.name='Anchor';
            var old=d.activeHistoryState;d.activeLayer.name='Redo';d.activeHistoryState=old;
            if(d.activeLayer.name!=='Anchor')throw Error('Redo fixture');
        ''')+'''return fixtureState(d);'''
        baseline=await test.step('text-reuse-baseline',lambda:native(test,setup))
        saved=await read()
        if saved['target']!=created['target'] or saved['object_xmp']!=created['object_xmp']:
            raise RuntimeError('隔离文档的原文字对象已改变')
        for split in (False,True):
            case='text-reuse-split' if split else 'text-reuse-update'
            current=await read()
            if current['target']!=saved['target'] or current['object_xmp']!=saved['object_xmp']:
                raise RuntimeError('原文字对象未恢复')
            before=await native(test,owned+FIXTURE_LAYER_STATE+'return fixtureState(d);')
            if before['history']!=baseline['history']:raise RuntimeError('原历史位置未恢复')
            changed=draft.replace('Alpha','AlphX')
            async def perform():
                if split:
                    _,receipt=await place(current,{'breaks':[draft.index('\r')+1,len(draft)]})
                    return receipt
                return json.loads((await write(current,changed))['result'])
            placed=await test.step(case,perform)
            latest=await read()
            ids=placed.get('layer_ids',[placed['layer_id']])
            if (placed.get('source_workspace')!='in-place' or placed.get('source_history')!='single-step' or
                    latest['target']['active_layer_id']!=ids[0] or len(set(ids))!=(2 if split else 1)):
                raise RuntimeError('原位文字对象或分组身份未确认')
            for i,value in enumerate(draft.split('\r') if split else [changed]):
                if i:
                    await native(test,owned+f'''
                        if(d.activeLayer.id!=={ids[0]}||d.layers[1].id!=={ids[i]})throw Error('Split order');
                        d.activeLayer=d.layers[1];return d.activeLayer.id;''')
                    latest=await read()
                model=text_object.read(latest['object_xmp'])
                if (model['layer']['text']['textKey']!=value or model['canvas']['resolution']!=dpi or
                        latest['target']['active_layer_id']!=ids[i]):
                    raise RuntimeError('随层分组文字内容或分辨率不一致')
                check_frame(source_frame(latest),source_frame(saved))
            if split:
                await native(test,owned+f'''
                    if(d.activeLayer.id!=={ids[1]}||d.layers[0].id!=={ids[0]})throw Error('Split selection');
                    d.activeLayer=d.layers[0];return d.activeLayer.id;''')
            await undo_placement(owned,case,before,placed,split)
            restored=await read()
            if restored['target']!=saved['target'] or restored['object_xmp']!=saved['object_xmp']:
                raise RuntimeError('原位操作撤销后文字源或选区未恢复')
            check_frame(object_frame(restored),object_frame(saved))

    async def check_table(snapshot,baseline,owned,dpi):
        cells=[['中文','Alpha'],['Beta','第二行']]
        first={'cells':cells,'layout':{'width':401,'height':186,'align':'center'},'position':[.23,.64],
               'style':{'mode':'grid','weights':[2,3],'alignments':['inherit','left'],'fill':[233,240,255],
                        'alternate_fill':[46,65,102],'padding':7,'radius':14}}
        async def write_table(source,params):
            value,_=await place(source,params)
            return value
        await test.step('text-table-place',lambda:write_table(snapshot,first))
        table=await read()
        xml=table['object_xmp'];frame=object_frame(table)
        model=text_object.read(xml)
        if model['schema']!=3 or model['table']!=cells or model['align']!='center' or model['style']!=first['style']:
            raise RuntimeError('表格内容或对齐方式缺失')
        if [model['canvas'][key] for key in ('width','height','resolution')]!=[401,186,dpi]:
            raise RuntimeError('表格画布尺寸未写入')
        w,h=frame[2]-frame[0],frame[7]-frame[1]
        x,y=math.floor(.23*(1500-w)+.5),math.floor(.64*(1200-h)+.5)
        check_frame(frame,[x,y,x+w,y,x+w,y+h,x,y+h])
        table_state=await native(test,owned+FIXTURE_LAYER_STATE+'return fixtureState(d);')
        table_id=table['target']['active_layer_id']
        async def check_background():
            import win32gui, win32process
            windows=[]
            def find(hwnd,_):
                if win32gui.GetClassName(hwnd)=='Photoshop' and win32process.GetWindowThreadProcessId(hwnd)[1]==test.host_pid:
                    windows.append(hwnd)
            win32gui.EnumWindows(find,None)
            if len(windows)!=1 or not text_canvas.connection(test.app.runtime,windows[0]):
                return {'skipped':'未连接 Photoshop 画布读取组件'}
            memory,background=await text_canvas.read(test.app.runtime,windows[0],table['target'],background=True,legacy_bridge=bridge)
            try:
                width,height=background['width'],background['height']
                at=(int((y+h/2)*height/1200)*width+int((x+w/2)*width/1500))*4
                if background['history']!=table_state['history'] or memory[at+3] or not any(memory[3::4]):
                    raise RuntimeError('表格背景未排除当前表格或未保留源文字图层')
                return {'width':width,'height':height,'history':background['history'],'table_excluded':True}
            finally:memory.close()
        await test.step('text-table-background',check_background)
        edited=[['中文','替换','New'],['Added','末行','尾']]
        update={'cells':edited,'layout':{'width':438,'height':213,'align':'right'},
                'style':{'mode':'tags','weights':[3,2,4],'alignments':['center','right','inherit'],'fill':[232,249,240],
                         'alternate_fill':[210,233,245],'padding':11,'radius':20}}
        response=await test.step('text-table-update',lambda:write_table(table,update))
        latest=await read()
        updated=text_object.read(latest['object_xmp'])
        if (latest['target']!=table['target'] or updated['table']!=edited or updated['align']!='right' or updated['style']!=update['style'] or
                [updated['canvas'][key] for key in ('width','height')]!=[438,213]):
            raise RuntimeError('更新后表格内容、图层或宽高不一致')
        w,h=438*w/401,213*h/186
        expected=[x,y,x+w,y,x+w,y+h,x,y+h]
        if json.loads(response['result']).get('placement_pixel_snap'):
            expected=[math.floor(n+.5) for n in expected]
        check_frame(object_frame(latest),expected)
        # Check Photoshop's Undo immediately, before a save or document switch.
        await test.step('text-table-update-undo',lambda:native(test,undo_fixture(owned,table_state,table_id)))
        restored=await read()
        if restored['object_xmp']!=xml or restored['target']!=table['target']:raise RuntimeError('表格撤销未恢复可编辑源')
        check_frame(object_frame(restored),frame)
        # A second consecutive scripted Undo is not available in some Photoshop
        # histories. Remove the verified test table and establish the vector-test baseline.
        return await test.step('text-table-cleanup',lambda:native(test,owned+FIXTURE_LAYER_STATE+f'''
            var source=null,before={json.dumps(baseline)};
            if(d.activeLayer.id!=={table_id}||d.activeLayer.kind!==LayerKind.SMARTOBJECT)
                throw Error('Table cleanup target changed');
            for(var i=0;i<d.layers.length;i++)if(d.layers[i].id===before.layer)source=d.layers[i];
            if(!source||source.kind!==LayerKind.TEXT)throw Error('Original fixture text missing');
            d.activeLayer.remove();d.activeLayer=source;
            if(fixtureLayers(d)!==before.layers)throw Error('Table cleanup changed other fixture layers');
            var dialogs=app.displayDialogs;
            try{{app.displayDialogs=DialogModes.NO;d.save();}}finally{{app.displayDialogs=dialogs;}}
            if(!d.saved)throw Error('Unable to save the vector-test baseline');
            return fixtureState(d);
        '''))

    densities=fixture_densities(test.report.get('profile'))
    for index,dpi in enumerate(densities,1):
        test.report['round']=index
        name='151500px text acceptance '+test.report['run_id']+' '+str(dpi)
        test.report['text_fixture']={'creation_unconfirmed':True,'name':name}
        test.report['cleanup']='retained-text-object-fixture'
        await test.save()
        fixture=await test.step('text-object-fixture',lambda:native(test,'''
            var s=stringIDToTypeID,r=new ActionReference();r.putProperty(s('property'),s('modalToolLevel'));r.putEnumerated(s('application'),s('ordinal'),s('targetEnum'));
            if(executeActionGet(r).getInteger(s('modalToolLevel'))!==0)throw Error('Native modal edit active');
            var ids=[],original=app.documents.length?app.activeDocument.id:null,tool=app.currentTool;
            for(var i=0;i<app.documents.length;i++)ids.push(app.documents[i].id);
            var d=app.documents.add(UnitValue(1500,'px'),UnitValue(1200,'px'),'''+str(dpi)+','+json.dumps(name)+''',NewDocumentMode.RGB,DocumentFill.TRANSPARENT,1,BitsPerChannelType.EIGHT,'sRGB IEC61966-2.1');
            var l=d.artLayers.add();l.kind=LayerKind.TEXT;var t=l.textItem;t.font='MicrosoftYaHei';t.size=UnitValue(20,'pt');
            '''+("t.kind=TextType.PARAGRAPHTEXT;t.width=UnitValue(1000,'px');t.height=UnitValue(900,'px');" if dpi==300 else '')+'''
            t.position=[UnitValue(30,'px'),UnitValue(100,'px')];t.contents='Alpha old \\u4e2d\\u6587\\rSecond paragraph';
            app.currentTool='moveTool';return {document_id:d.id,layer_id:l.id,original:original,documents:ids,tool:tool};
        '''))
        test.report['text_fixture']=fixture
        test.report['cleanup']='retained-text-object-fixture'
        await test.save()
        names=[name,name+'.psd']
        owned=owned_document(fixture['document_id'],names)
        if test.report.get('profile') in ('text-object-history','text-object-reuse'):
            if test.report['profile']=='text-object-reuse':
                await check_reuse(owned,dpi)
            else:
                await check_history(owned,False,dpi==72)
                await check_history(owned,True,dpi==300)
            await test.step('text-object-history-close',lambda:cleanup(test))
            test.report['cleanup']='verified-closed-and-original-restored'
            await test.save()
            continue
        if not in_place:
            unsaved=await native(test,owned+FIXTURE_LAYER_STATE+'''
                if(d.saved)throw Error('Expected a never-saved text fixture');
                return fixtureState(d);
            ''')
            fresh_text=await read()
            if fresh_text['target']['document_id']!=fixture['document_id']:raise RuntimeError('未保存的隔离文字目标不一致')
            await test.step('text-object-unsaved-create',lambda:write(fresh_text,fresh_text['text']))
            unsaved_object=await read()
            await test.step('text-object-unsaved-undo',lambda:native(test,undo_fixture(owned,unsaved,unsaved_object['target']['active_layer_id'])))
            if (await read())['target']!=fresh_text['target']:raise RuntimeError('未保存文字的撤销选层不一致')
            # Use a pixel layer as the insertion anchor. A second read and Undo
            # establish that the PDF retains its source and leaves that layer intact.
            anchor=await native(test,owned+FIXTURE_LAYER_STATE+'''
                var layer=d.artLayers[d.artLayers.length-1];
                if(!layer.visible||layer.kind!==LayerKind.NORMAL)throw Error('Missing owned pixel anchor');
                d.activeLayer=layer;return fixtureState(d);''')
            new_snapshot=(await test.test_read(text_inspect=True,text_fast=True,new_text=True))['text']
            if new_snapshot.get('new_text') is not True or new_snapshot['target']['active_layer_id']!=anchor['layer']:
                raise RuntimeError('新文字放置图层未确认')
            draft='中文 New'
            plan=compute('',{'revision':new_snapshot['revision'],'draft':draft,'operation':'edit'})
            async def create_new():
                _,receipt=await place(new_snapshot,{'new_text':True,**{k:plan[k] for k in ('value','origins','count')}})
                return receipt
            placed=await test.step('text-object-from-canvas',create_new)
            reread=await read()
            if text_object.read(reread['object_xmp'])['layer']['text']['textKey']!=draft:
                raise RuntimeError('新文字源与画布草稿不一致')
            await test.step('text-object-from-canvas-undo',lambda:native(test,undo_fixture(owned,anchor,placed['layer_id'])))
            new_snapshot=(await test.test_read(text_inspect=True,text_fast=True,new_text=True))['text']
            await test.step('text-object-from-canvas-again',create_new)
            created=await read()
            placed_state=await native(test,owned+FIXTURE_LAYER_STATE+'return fixtureState(d);')
            change=compute(draft,{'revision':created['revision'],'draft':'中文 Now','operation':'edit'})
            async def update_new():
                _,receipt=await place(created,{key:change[key] for key in ('value','origins','count')})
                return receipt
            updated=await test.step('text-object-from-canvas-update',update_new)
            latest=await read()
            if (placed.get('source_workspace')!='external' or updated.get('source_workspace')!='external' or
                    updated.get('placement')!='original-layer' or latest['target']!=created['target'] or
                    text_object.read(latest['object_xmp'])['layer']['text']['textKey']!='中文 Now'):
                raise RuntimeError('外部文字 PDF 或原层替换凭据不一致')
            check_frame(source_frame(latest),source_frame(created))
            await test.step('text-object-from-canvas-update-undo',lambda:native(test,undo_fixture(owned,placed_state,updated['layer_id'])))
            restored_new=await read()
            if restored_new['object_xmp']!=created['object_xmp']:
                raise RuntimeError('撤销更新后文字源不一致')
            # A new external source must also survive a later edit that needs
            # Photoshop typography. Test the transition before deleting the fixture.
            await test.step('text-object-from-canvas-tracking',lambda:write(restored_new,draft,{'tracking':35}))
            styled=await read()
            if (styled['target']!=created['target'] or
                    any(row['textStyle'].get('tracking')!=35 for row in text_object.read(styled['object_xmp'])['layer']['text']['textStyleRange'])):
                raise RuntimeError('新文字切换为 Photoshop 字距排版后未保留原图层或样式')
            await test.step('text-object-from-canvas-tracking-undo',lambda:native(test,undo_fixture(owned,placed_state,updated['layer_id'])))
            await native(test,owned+FIXTURE_LAYER_STATE+f'''
                if(d.activeLayer.id!=={updated['layer_id']}||d.activeLayer.kind!==LayerKind.SMARTOBJECT)
                    throw Error('Owned text object changed before cleanup');
                d.activeLayer.remove();
                if(fixtureLayers(d)!=={json.dumps(anchor['layers'])})throw Error('Canvas fixture layers changed');
                var r=new ActionReference(),a=new ActionDescriptor();
                r.putIdentifier(stringIDToTypeID('layer'),{anchor['layer']});a.putReference(stringIDToTypeID('null'),r);
                a.putBoolean(stringIDToTypeID('makeVisible'),false);executeAction(stringIDToTypeID('select'),a,DialogModes.NO);
                return d.activeLayer.id;''')
            await native(test,owned+f'''
                if(d.activeLayer.id!=={anchor['layer']})throw Error('Canvas anchor changed');
                var ref=new ActionReference(),a=new ActionDescriptor();
                ref.putIdentifier(stringIDToTypeID('layer'),{unsaved['layer']});a.putReference(stringIDToTypeID('null'),ref);
                a.putBoolean(stringIDToTypeID('makeVisible'),false);executeAction(stringIDToTypeID('select'),a,DialogModes.NO);
                if(d.activeLayer.id!=={unsaved['layer']})throw Error('Source layer not restored');return d.activeLayer.id;''')
        # Only the verified fixture is saved to this fresh path.
        saved_path=files/(name+'.psd')
        baseline=await test.step('text-object-saved-baseline',lambda:native(test,owned+FIXTURE_LAYER_STATE+'''
            var text=d.activeLayer,group=d.layerSets.add();
            var visible=group.artLayers.add(),hidden=group.artLayers.add();hidden.visible=false;d.activeLayer=text;
            var file=new File('''+json.dumps(saved_path.as_posix())+''');
            if(file.exists)throw Error('Original fixture path already exists');
            var options=new PhotoshopSaveOptions(),dialogs=app.displayDialogs;options.layers=true;
            try{app.displayDialogs=DialogModes.NO;d.saveAs(file,options,false,Extension.LOWERCASE);}
            finally{app.displayDialogs=dialogs;}
            if(d.activeLayer.id!==text.id||!file.exists||!d.saved||!visible.visible||hidden.visible)throw Error('Isolated saved baseline failed');
            return fixtureState(d);
        '''))
        snap=await read()
        if snap['target']['document_id']!=fixture['document_id']:raise RuntimeError('隔离文字目标不一致')
        if not in_place and snap.get('table_document'):
            baseline=await check_table(snap,baseline,owned,dpi)
            snap=await read()
        await test.step('text-object-create',lambda:write(snap,snap['text'],{'tracking':35}))
        created=await read();model=text_object.read(created['object_xmp'])
        if model['schema']!=1 or model['layer']['text']['textKey']!=snap['text'] or any(row['textStyle'].get('tracking')!=35 for row in model['layer']['text']['textStyleRange']):raise RuntimeError('PS原生文字源或字距不一致')
        original_frame=object_frame(created)
        original_source_frame=source_frame(created)
        if text_object.render_bounds(created['object_xmp'],model['canvas']) is None:
            raise RuntimeError('未生成带原稿坐标的紧凑 PDF')
        await test.step('text-object-create-undo',lambda:native(test,undo_fixture(owned,baseline,created['target']['active_layer_id'])))
        restored=await read()
        if restored['target']!=snap['target'] or restored['text']!=snap['text']:raise RuntimeError('撤销后文字源目标不一致')
        # The scripting undo event removes the scripted step from the history.
        # Make a new, identified request from the verified state for the update test.
        await test.step('text-object-create-again',lambda:write(restored,snap['text'],{'tracking':35}))
        created=await read()
        check_frame(object_frame(created),original_frame)
        original_id=created['target']['active_layer_id'];original_xmp=created['object_xmp']
        original_baseline=await native(test,owned+FIXTURE_LAYER_STATE+'return fixtureState(d);')
        unique=await test.step('text-object-update-unique',lambda:write(created,snap['text'].replace('old','solo')))
        unique_receipt=json.loads(unique['result'])
        unique_snapshot=await read()
        if (unique_receipt.get('placement')!='original-layer' or unique_snapshot['target']!=created['target'] or
                text_object.read(unique_snapshot['object_xmp'])['layer']['text']['textKey']!=snap['text'].replace('old','solo')):
            raise RuntimeError('未共享的矢量文字更新未保留原图层')
        check_frame(source_frame(unique_snapshot),original_source_frame)
        await test.step('text-object-update-unique-undo',lambda:native(test,undo_fixture(owned,original_baseline,original_id)))
        unique_undo=await read()
        if unique_undo['target']!=created['target'] or unique_undo['object_xmp']!=original_xmp:
            raise RuntimeError('原图层更新撤销后文字源不一致')
        # Scale about the placement centre and translate the copy. Layer.resize
        # may anchor on visible layer bounds, so measure translation separately.
        scaled=await test.step('text-object-scale',lambda:native(test,owned+'''
            var l=d.activeLayer.duplicate();d.activeLayer=l;
            var s=stringIDToTypeID;
            function frame(){var r=new ActionReference();r.putProperty(s('property'),s('smartObjectMore'));r.putIdentifier(s('layer'),l.id);
                var values=executeActionGet(r).getObjectValue(s('smartObjectMore')).getList(s('transform')),points=[];
                for(var i=0;i<values.count;i++)points.push(values.getDouble(i));return points;}
            l.resize(200,200,AnchorPosition.MIDDLECENTER);var before=frame();
            l.translate(UnitValue(17,'px'),UnitValue(9,'px'));return {copy_id:l.id,before_move:before};
        '''))
        copied=await read()
        if copied['target']['active_layer_id']!=scaled['copy_id']:raise RuntimeError('缩放副本选择不一致')
        copied_frame=object_frame(copied)
        copied_source_frame=source_frame(copied)
        before_move=object_frame({'object_frame':scaled['before_move']})
        for index in range(0,8,2):
            if (abs((before_move[index]-before_move[0])-2*(original_frame[index]-original_frame[0]))>.02 or
                abs((before_move[index+1]-before_move[1])-2*(original_frame[index+1]-original_frame[1]))>.02):
                raise RuntimeError('文字对象副本的实际缩放比例与 200% 不一致')
        check_frame(copied_frame,[value+offset for value,offset in zip(before_move,[17,9]*4)])
        copied_baseline=await native(test,owned+FIXTURE_LAYER_STATE+'return fixtureState(d);')
        shared=await test.step('text-object-update',lambda:write(copied,snap['text'].replace('old','new'),{'tracking':-10}))
        if json.loads(shared['result']).get('placement')!='independent-copy':
            raise RuntimeError('共享文字对象未创建独立内容')
        updated=await read();updated_id=updated['target']['active_layer_id']
        if updated_id==scaled['copy_id']:raise RuntimeError('共享文字对象被原位更新')
        check_frame(source_frame(updated),copied_source_frame)
        updated_text=text_object.read(updated['object_xmp'])['layer']['text']
        if updated_text['textKey']!=snap['text'].replace('old','new') or any(row['textStyle'].get('tracking')!=-10 for row in updated_text['textStyleRange']):raise RuntimeError('更新正文或字距不一致')
        await test.step('text-object-update-undo',lambda:native(test,undo_fixture(owned,copied_baseline,updated_id)))
        restored_copy=await read()
        if restored_copy['target']!=copied['target'] or restored_copy['object_xmp']!=copied['object_xmp']:raise RuntimeError('撤销后矢量文字源不一致')
        check_frame(object_frame(restored_copy),copied_frame)
        await test.step('text-object-update-again',lambda:write(restored_copy,snap['text'].replace('old','new'),{'tracking':-10}))
        updated=await read();updated_id=updated['target']['active_layer_id']
        check_frame(source_frame(updated),copied_source_frame)
        if text_object.read(updated['object_xmp'])['layer']['text']!=updated_text:raise RuntimeError('再次更新文字源不一致')
        path=files/('reopen-'+str(dpi)+'.psd')
        await test.step('text-object-save-close',lambda:native(test,owned+'''
            var s=stringIDToTypeID;
            function metadata(){var r=new ActionReference();r.putProperty(s('property'),s('XMPMetadataAsUTF8'));r.putIdentifier(s('layer'),d.activeLayer.id);return executeActionGet(r).getString(s('XMPMetadataAsUTF8'));}
            function select(id){for(var i=0;i<d.layers.length;i++)if(d.layers[i].id===id){d.activeLayer=d.layers[i];return;}throw Error('Owned layer missing');}
            var after=metadata();
            select('''+str(original_id)+''');if(metadata()!=='''+json.dumps(original_xmp)+''')throw Error('Original instance changed');select('''+str(updated_id)+''');
            var file=new File('''+json.dumps(path.as_posix())+''');if(file.exists)throw Error('Persistence identity reused');
            var options=new PhotoshopSaveOptions(),dialogs=app.displayDialogs;options.layers=true;
            try{app.displayDialogs=DialogModes.NO;d.saveAs(file,options,true,Extension.LOWERCASE);}
            finally{app.displayDialogs=dialogs;}
            d.close(SaveOptions.DONOTSAVECHANGES);
            d=app.open(file);select('''+str(updated_id)+''');if(metadata()!==after)throw Error('Saved source mismatch');d.close(SaveOptions.DONOTSAVECHANGES);
            var ids=[];for(var i=0;i<app.documents.length;i++)ids.push(app.documents[i].id);
            if(encode(ids)!=='''+json.dumps(json.dumps(fixture['documents'],separators=(',',':')))+''')throw Error('Original document inventory changed');
            '''+("for(var i=0;i<app.documents.length;i++)if(app.documents[i].id==="+str(fixture['original'])+"){app.activeDocument=app.documents[i];break;}" if fixture['original'] is not None else '')+'''
            app.currentTool='''+json.dumps(fixture['tool'])+''';return {original_instance_unchanged:true,psd_reopened:true,owned_closed:true};
        '''))
        test.report['cleanup']='verified-closed-and-original-restored'
        test.report.pop('text_fixture',None)
        await test.save()


async def cleanup(test):
    fixture=test.report['text_fixture'];run_id=test.report['run_id']
    if len(run_id)!=32 or any(c not in '0123456789abcdef' for c in run_id):raise ValueError('Invalid fixture owner')
    doc_id=fixture.get('document_id');round_number=test.report.get('round')
    densities=fixture_densities(test.report.get('profile'))
    if type(doc_id) is not int or doc_id<=0 or type(round_number) is not int or not 1<=round_number<=len(densities):
        raise ValueError('Unconfirmed fixture identity')
    documents=fixture.get('documents');original=fixture.get('original');tool=fixture.get('tool')
    if (not isinstance(documents,list) or any(type(i) is not int or i<=0 for i in documents) or
            original is not None and (type(original) is not int or original not in documents) or not isinstance(tool,str)):
        raise ValueError('Original document identity missing')
    name='151500px text acceptance '+run_id+' '+str(densities[round_number-1])
    restore=("for(var i=0;i<app.documents.length;i++)if(app.documents[i].id==="+str(original)+"){app.activeDocument=app.documents[i];break;}" if original is not None else '')
    names=[name,name+'.psd']
    name_changed='&&'.join('app.activeDocument.name!=='+json.dumps(item) for item in names)
    result=await native(test,"if(!app.documents.length||app.activeDocument.id!=="+str(doc_id)+"||("+name_changed+"))throw Error('Owned fixture target changed');app.activeDocument.close(SaveOptions.DONOTSAVECHANGES);var ids=[];for(var i=0;i<app.documents.length;i++)ids.push(app.documents[i].id);if(encode(ids)!=="+json.dumps(json.dumps(documents,separators=(',',':')))+")throw Error('Original inventory mismatch');"+restore+"app.currentTool="+json.dumps(tool)+";return {closed_owned_document:true,original_active_restored:true};")
    test.report.pop('text_fixture')
    return result
