// Verifies request fencing; simulation cannot establish actual UXP loading.
const fs = require('node:fs'), vm = require('node:vm'), assert = require('node:assert/strict');
const createTextTools = require('../uxp/offline-probe/src/text.js');
const source = fs.readFileSync('uxp/offline-probe/main.js', 'utf8');
async function main() {
  const files = new Map(), writes = [];
  let tableLayer=2,tableHistory=73,tableXmp='',tableWrites=0,canvasCalls=0,blocked=0;
  const folder = {
    createFile: async name => ({name,write: async text => {
      if(name.startsWith('dimension-') && name.endsWith('-response.json') && blocked++===0)throw Error('file busy');
      files.set(name, text); writes.push({name, value: name.endsWith('.jsx')?text:JSON.parse(text)});
      if(name.startsWith('legacy-prepared-')){
        const ready=JSON.parse(text),{schema,id,operation,token,session}=ready;
        const accepted=JSON.parse(files.get('result-'+id+'.json'));
        assert.equal(accepted.phase,'accepted','A durable acceptance must precede native table dispatch');
        assert.equal(accepted.session,session);
        assert.equal(ready.prepared.kind,'new-table');
        assert.equal(ready.prepared.anchor_history,tableHistory);
        assert.equal(ready.prepared.source.schema,3);
        ++tableWrites;
        tableLayer=31;tableHistory++;tableXmp='owned-table-xmp';
        const identity={schema,id,operation,token,session};
        files.set('legacy-result-'+id+'.json',JSON.stringify({...identity,phase:'completed',result:{verified:true,layer_id:tableLayer}}));
        files.set('legacy-exited-'+id+'.json',JSON.stringify({...identity,exited:true}));
        files.set('text-object-final-'+id+'.json',JSON.stringify({...identity,xmp:tableXmp}));
      }
    }}),
    getEntry: async name => {
      if(!files.has(name))throw Error('missing');
      return {read:async()=>files.get(name)};
    }
  };
  let tick,dirty,activeTool={classID:"moveTool",isModal:false};
  let now=Date.now();
  class Clock extends Date {static now(){return now;}}
  let selection={session:'test',document_id:1,layer_ids:[2],kind:'pixel',mask:15};
  const manifest = JSON.parse(fs.readFileSync('uxp/offline-probe/manifest.json','utf8'));
  let redrawCalls=0,refreshTokens=0,redrawResult='PSMENU_REDRAW_OK';
  let pasteCommands=['shape.pasteFill'], pasteFault='', copies=0, pastes=0, pasteOptions=0, captures=0, knownStyle=false;
  let clipboardTarget,knownFill=false,beforeFreshContext;
  let splits=0,effectInspects=0,effectWrites=0,effectUnknown=false;
  const effectWriteDiagnostic={schema:1,route:'multiGet',paint_matches:true,
    layer_fields_match:true,protected_effect_matches:false,
    protected_effect:{gradient_fill:[{field:'mode',change:'changed'}]}};
  const scheduled=[];
  function clipboardLabels(session) {
    clipboardTarget={session,document_id:1,active_layer_id:2,layer_ids:[2]};
    const tablePS={app:{activeDocument:{width:1500,height:1000,resolution:72,mode:'rgb',bitsPerChannel:8,
      colorProfileName:'sRGB IEC61966-2.1'}},constants:{DocumentMode:{RGB:'rgb'},BitsPerChannelType:{EIGHT:8}},
      core:{getActiveTool:async()=>activeTool},action:{batchPlay:async commands=>commands.map(command=>{
        if(command._obj==='multiGet')return {layerID:tableLayer,layerKind:5};
        assert.equal(command._obj,'get','Table preflight must never write through UXP');
        switch(command._target[0]._property||command._target[0]._ref){
          case 'historyState':return {ID:tableHistory};
          case 'XMPMetadataAsUTF8':return {XMPMetadataAsUTF8:tableXmp};
          case 'smartObjectMore':return {smartObjectMore:{}};
          case 'smartObject':return {smartObject:{placed:{_value:'vectorData'},linked:false}};
          default:throw Error('Unexpected table preflight read');
        }
      })}};
    const tableTools=createTextTools(tablePS,session,async()=>({session,document_id:1,
      active_layer_id:tableLayer,layer_ids:[tableLayer]}));
    return {isolationID:()=>undefined,interfacePreferences:async()=>({}),selectionContext:()=>selection,
      readDimensionCanvas:async request=>{
        canvasCalls++;
        assert.equal(JSON.parse(files.get('dimension-'+request.id+'-started.json')).session,session);
        return {verified:true,frame_id:request.id};
      },
      readTextCanvas:async request=>{
        canvasCalls++;
        assert.equal(JSON.parse(files.get('dimension-'+request.id+'-started.json')).session,session);
        return {frame_id:request.id};
      },
      readText:tableTools.read,prepareLegacyText:tableTools.prepareObject,finishLegacyText:tableTools.finishObject,
      selectionContextFresh:async()=>{
        if(beforeFreshContext)await beforeFreshContext();
        return selection;
      },documentTarget:()=>({session:'test',document_ids:[1],active_document_id:1}),
      isShapeTool:()=>false,selectionMatches:()=>true,
      observeEffectGradient:async target=>{
        effectInspects++;
        assert.deepEqual(JSON.parse(JSON.stringify(target)),clipboardTarget);
        return {available:false,diagnostic:{schema:1,route:'multiGet',guard:'layer_effects_missing'}};
      },
      hasKnownStyleClipboard:()=>knownStyle,
      captureKnownStyleTarget:async()=>{
        captures++;
        if(pasteFault==='binding changed')throw Error('Clipboard target changed during binding');
        return {target:clipboardTarget,binding:'native-am'};
      },
      clipboardSmartCopy:async value=>{
        copies++;
        if(value.command)assert.deepEqual(JSON.parse(JSON.stringify(value.target)),clipboardTarget);
        else assert.equal(Object.keys(value).length,0);
        return {target:clipboardTarget,executed:true,command:value.command||'copyStyle',verified:true,count:1,
          ...(!value.command?{copy_timing:{route:'cached-style',options_ms:3,modal_wait_ms:4,
            precheck_ms:5,native_copy_ms:6,postcheck_ms:7}}:{})};
      },
      clipboardOptions:async (mode,keepSource,options)=>{
        assert.equal(mode,'paste');
        assert.equal(keepSource,false);
        assert.equal(options.preferKnownFill,true);
        pasteOptions++;
        if(pasteFault==='expiry')now+=6000;
        return {commands:pasteCommands,target:clipboardTarget,...(knownFill?{route:'known-shape-fill'}:{})};
      },
      setLabel:async (request,io,deferFillFeedback)=>{
        const accepted=JSON.parse(files.get('result-'+request.id+'.json'));
        assert.equal(accepted.phase,'accepted');
        if(request.command==='gradient.effect'){
          effectWrites++;
          assert.deepEqual(JSON.parse(JSON.stringify(request.target)),clipboardTarget);
          const failure=Error('叠加渐变或保留样式读回不符');
          io.reportEffectWriteMismatch(effectWriteDiagnostic);
          failure.resultUnknown=effectUnknown;
          throw failure;
        }
        if(request.command==='text.split'){
          splits++;
          assert.deepEqual(JSON.parse(JSON.stringify(request.target)),clipboardTarget);
          const failure=Error('文字拆分提交结果待核对');failure.resultUnknown=true;throw failure;
        }
        pastes++;
        assert.deepEqual(accepted.captured_target,clipboardTarget);
        assert.equal(request.command,knownStyle?'pasteStyle':pasteCommands[0]);
        assert.equal(request.known_style_paste,knownStyle||undefined);
        assert.equal(deferFillFeedback,knownFill && clipboardTarget.layer_ids.length===1 && request.command==='shape.pasteFill');
        assert.deepEqual(request.target,clipboardTarget);
        if(pasteFault==='unknown'){
          const failure=Error('rollback evidence unavailable');failure.resultUnknown=true;throw failure;
        }
        if(pasteFault==='locked')return {verified:true,count:0,not_executed:true};
        if(pasteFault==='changed'){
          const failure=Error('Caps target changed');failure.notExecuted=true;throw failure;
        }
        if(pasteFault==='cancel')return {verified:true,count:0,cancelled:true};
        const count=clipboardTarget.layer_ids.length;
        return deferFillFeedback?{verified:true,count,paint_paste_timing:{after_snapshot_ms:1,feedback_prepare_ms:0}}:
          {verified:true,count,selection_context:{...selection,session}};
      }};
  }
  const uxp = {host:{version:'24.1.0'},storage: {localFileSystem: {getDataFolder: async () => folder,
    createSessionToken:entry=>{assert.equal(entry.name,'preview-redraw-24.jsx');refreshTokens++;return 'fixed-refresh-session-token';},
    getPluginFolder: async () => ({getEntry:async () => ({read:async () => JSON.stringify(manifest)})})}}};
  const app = {documents: [{title: 'untitled'}], activeDocument: {title: 'untitled'}};
  const context = {module: {exports: {}}, console, Date:Clock,
    setTimeout:(callback,delay,...args)=>{
      if(delay===0){scheduled.push(()=>callback(...args));return null;}
      return setTimeout(callback,delay,...args);
    },clearTimeout,
    require: name => name === 'photoshop' ? {app,core:{getActiveTool:async()=>activeTool},action:{addNotificationListener:(events,callback)=>{dirty=callback;},batchPlay:async descriptors=>{
      redrawCalls++;assert.equal(descriptors.length,1);const c=descriptors[0];
      assert.equal(c._obj,'AdobeScriptAutomation Scripts');assert.equal(c.javaScript._path,'fixed-refresh-session-token');
      assert.equal(c._options.dialogOptions,'silent');return [{javaScriptMessage:redrawResult}];
    }}} : name === 'uxp' ? uxp : name === './labels.js' ? ((_ps,session)=>clipboardLabels(session)) : 'test-token',
    setInterval: (fn,ms) => { if(ms===16)tick = fn; }, fetch: () => {throw Error('network must not be used');}};
  vm.runInNewContext(source, context);
  await new Promise(resolve => setImmediate(resolve));
  const heartbeat=writes.find(w=>w.name==='probe-last.json').value;
  assert.equal(heartbeat.phase, 'ready');
  assert.equal(heartbeat.document_redraw_available, false);
  assert.equal(heartbeat.photoshop_version, '24.1.0');
  assert.equal(heartbeat.plugin_name,manifest.name);
  assert.equal(heartbeat.command_label,'检查连接');
  assert.equal(JSON.parse(files.get('layer-context.json')).kind,'pixel');
  for(const classID of ['typeCreateOrEditTool','typeVerticalCreateOrEditTool','typeCreateMaskTool','typeVerticalCreateMaskTool','typeMaskTool','typeVerticalMaskTool']){
    for(const state of ['enter','exit']){
      activeTool={classID,isModal:state==='enter'};
      dirty('toolModalStateChanged',{state:{_value:state},kind:{_value:'tool'},tool:{ID:'test-only'}});
      await new Promise(resolve=>setImmediate(resolve));
      const observed=JSON.parse(files.get('input-tool-event.json'));
      assert.equal(observed.tool,classID);assert.equal(observed.state,state);
    }
  }
  activeTool={classID:'moveTool',isModal:false};
  const eventCount=writes.filter(w=>w.name==='input-tool-event.json').length;
  dirty('toolModalStateChanged',{state:{_value:'exit'},kind:{_value:'tool'},tool:{ID:'test-only'}});
  await new Promise(resolve=>setImmediate(resolve));
  assert.equal(writes.filter(w=>w.name==='input-tool-event.json').length,eventCount);
  const submit = async values => {
    files.set('probe-request.json', JSON.stringify({id: 'one', token: 'test-token',
      operation: 'inspect', expires_at_ms: Date.now() + 5000, ...values}));
    now+=100;await tick();
  };
  await submit({token: 'wrong'});
  await submit({expires_at_ms: Date.now() - 1});
  await submit({operation: 'color'});
  await submit({expires_at_ms: Date.now() + 60000});
  assert.equal(files.has('probe-response.json'), false);
  await submit({});
  assert.equal(JSON.parse(files.get('probe-response.json')).id, 'one');
  assert.equal(JSON.parse(files.get('probe-response.json')).document_count, 1);
  await submit({});
  assert.equal(writes.filter(x => x.name === 'probe-response.json').length, 1);
  await submit({id: 'two'});
  assert.equal(JSON.parse(files.get('probe-response.json')).id, 'two');
  for(const [i,payload] of [{dimension_inspect:true},{dimension_canvas:{revision:'old',history:8}}].entries()){
    const id=('ef'+i).padEnd(32,'b');
    const expired={id,...payload,session:heartbeat.session,expires_at_ms:now-1};
    await submit({...expired,session:'disconnected'});
    assert.equal(JSON.parse(files.get('probe-response.json')).id,i===0?'two':'ef0'.padEnd(32,'b'));
    await submit(expired);
    const denied=JSON.parse(files.get('probe-response.json'));
    assert.equal(denied.id,id);
    assert.equal(denied.phase,'failed');
    assert.equal(denied.not_executed,true);
    assert.match(denied.error,/标注读取开始前已过期/);
    await submit(expired);
    assert.equal(writes.filter(x=>x.name==='probe-response.json' && x.value.id===id).length,1);
  }
  {
    const id='ec'.repeat(16),request={id,dimension_canvas:{revision:'test',history:5},dimension_receipt:true,
      session:heartbeat.session,expires_at_ms:now+5000};
    const prior=files.get('probe-response.json');
    await submit(request);
    const out=JSON.parse(files.get('dimension-'+id+'-response.json'));
    assert.equal(out.result.frame_id,id);
    assert.equal(out.phase,'completed');
    assert.equal(files.get('probe-response.json'),prior);
    await submit(request);
    assert.equal(blocked,2);
    assert.equal(canvasCalls,1);
    for(const expired of [false,true]){
      const id=(expired?'ed':'ee').repeat(16);
      const text={id,text_canvas:{revision:'text',history:5},dimension_receipt:true,
        session:heartbeat.session,expires_at_ms:now+(expired?-1:5000)};
      await submit(text);await submit(text);
      const result=JSON.parse(files.get('dimension-'+id+'-response.json'));
      assert.equal(result.phase,expired?'failed':'completed');
      assert.equal(files.get('probe-response.json'),prior);
      assert.equal(canvasCalls,2);
    }
  }
  selection={...selection,kind:'background',mask:1};now+=100;dirty();await tick();
  assert.equal(JSON.parse(files.get('layer-context.json')).mask,1);
  const count=writes.filter(w=>w.name==='layer-context.json').length;
  now+=100;dirty();await tick();assert.equal(writes.filter(w=>w.name==='layer-context.json').length,count);
  assert.equal(typeof context.redrawLegacyPreview,'undefined');
  assert.equal(refreshTokens,0);assert.equal(redrawCalls,0);
  assert.equal(source.includes('AdobeScriptAutomation Scripts'),false,'Production must not route preview through nested JSX');
  let localReads=0,releaseRead;
  const read=context.boundedPreviewRead(()=>{localReads++;return new Promise(resolve=>{releaseRead=resolve;});},10);
  assert.equal(await read(),null);assert.equal(await read(),null);
  assert.equal(localReads,1,'A stalled local read must not create a queue of orphaned reads');
  releaseRead({seq:1});await new Promise(resolve=>setImmediate(resolve));
  assert.equal((await read()).seq,1,'A slow completed read must remain available on the next poll');
  assert.equal(localReads,1);
  assert.equal(await read(),null);assert.equal(localReads,2,'A completed read allows the next fresh mailbox read');
  releaseRead({seq:2});
  const failing=context.boundedPreviewRead(async()=>{throw Error('local read failed');},10);
  assert.equal(await failing(),null);
  let serial=1;
  const smart=async values=>{
    const id=(serial++).toString(16).padStart(32,'0');
    await submit({id,session:heartbeat.session,expires_at_ms:now+5000,...values});
    const response=JSON.parse(files.get('probe-response.json'));
    return {id,response:response.id===id?response:null,durable:files.get('result-'+id+'.json')};
  };
  const badCopy=await smart({clipboard_smart_copy:{target:clipboardTarget}});
  assert.equal(badCopy.response,null);assert.equal(copies,0);
  const directCopy=await smart({clipboard_smart_copy:{}});
  assert.equal(directCopy.response.clipboard_result.command,'copyStyle');
  assert.deepEqual(directCopy.response.clipboard_result.copy_timing,
    {route:'cached-style',options_ms:3,modal_wait_ms:4,precheck_ms:5,native_copy_ms:6,postcheck_ms:7});
  assert.ok(Number.isFinite(directCopy.response.clipboard_picked_at_ms));
  assert.ok(Number.isFinite(directCopy.response.timings_ms.operation_ms));
  assert.equal(directCopy.durable,undefined,'Read-only copy must not consume a durable write slot');
  assert.equal(copies,1);
  const copyExpired=await smart({clipboard_smart_copy:{},expires_at_ms:now-1});
  assert.equal(copyExpired.response.not_executed,true);assert.equal(copyExpired.durable,undefined);
  assert.equal(copies,1);
  const fixedCopy=await smart({clipboard_smart_copy:{command:'shape.copyPaint',target:clipboardTarget}});
  assert.equal(fixedCopy.response.clipboard_result.command,'shape.copyPaint');
  assert.equal(fixedCopy.durable,undefined);
  const fixedWithStyle=await smart({clipboard_smart_copy:{command:'shape.copyFillStyle',target:clipboardTarget}});
  assert.equal(fixedWithStyle.response,null);assert.equal(copies,2);
  const paste={operation:'set_label',command:'clipboard.smartPaste',capture_current:true,capture_session:heartbeat.session};
  const badPaste=await smart({...paste,target:clipboardTarget});
  assert.equal(badPaste.response,null);assert.equal(badPaste.durable,undefined);
  pasteCommands=['shape.pasteFill','pasteStyle'];
  const chooser=await smart(paste);
  assert.equal(chooser.response.result.not_executed,true);
  assert.deepEqual(chooser.response.result.commands,pasteCommands);
  assert.equal(JSON.parse(chooser.durable).phase,'completed');assert.equal(pastes,0);
  pasteCommands=[];
  const empty=await smart(paste);
  assert.equal(empty.response.result.not_executed,true);
  assert.deepEqual(empty.response.result.commands,[]);assert.equal(pastes,0);
  pasteCommands=['shape.pasteFill'];
  const applied=await smart(paste);
  assert.equal(applied.response.result.executed,true);
  assert.deepEqual(applied.response.result.selection_context.layer_ids,[2]);
  assert.equal(JSON.parse(applied.durable).layer_context,undefined,'Smart paste publishes its terminal before checking the Photoshop selection for feedback');
  assert.equal(applied.response.result.command,'shape.pasteFill');assert.equal(pastes,1);
  pasteFault='expiry';
  const pasteExpired=await smart(paste);
  assert.equal(pasteExpired.response.phase,'failed');
  assert.equal(pasteExpired.response.not_executed,true);
  assert.equal(pasteExpired.response.result_unknown,false);assert.equal(pastes,1);
  pasteFault='cancel';
  const cancelled=await smart(paste);
  assert.equal(cancelled.response.result.cancelled,true);assert.equal(pastes,2);
  pasteFault='unknown';
  const pending=await smart(paste);
  assert.equal(pending.response.phase,'failed');
  assert.equal(JSON.parse(pending.durable).result_unknown,true);
  await tick();assert.equal(pastes,3,'An accepted paste with unknown rollback is never replayed');
  assert.equal(pasteOptions,6);assert.equal(captures,0);
  knownStyle=true;pasteFault='';
  const forged=await smart({...paste,known_style_paste:true});
  assert.equal(forged.response,null);assert.equal(forged.durable,undefined);
  const style=await smart(paste);
  assert.equal(style.response.clipboard_route,'known-style');
  assert.equal(style.response.clipboard_binding,'native-am');
  assert.equal(style.response.result.command,'pasteStyle');
  assert.equal(style.response.result.executed,true);
  assert.ok(style.response.result.selection_context);
  assert.equal(style.response.result.paint_paste_timing,undefined);
  for(const key of ['clipboard_bind_ms','clipboard_bound_receipt_ms','clipboard_execute_ms'])
    assert.ok(Number.isFinite(style.response.timings_ms[key]),key);
  assert.equal(captures,1);assert.equal(pasteOptions,6);
  pasteFault='binding changed';
  const misbound=await smart(paste);
  assert.equal(misbound.response.phase,'failed');assert.equal(misbound.response.not_executed,true);
  assert.equal(JSON.parse(misbound.durable).captured_target,undefined);
  assert.equal(pastes,4,'Failed binding never reaches the executor');
  pasteFault='locked';
  const locked=await smart(paste);
  assert.equal(locked.response.phase,'completed');assert.equal(locked.response.result.executed,false);
  assert.equal(locked.response.result.not_executed,true);assert.deepEqual(locked.response.result.commands,[]);
  pasteFault='changed';
  const changed=await smart(paste);
  assert.equal(changed.response.phase,'failed');assert.equal(changed.response.not_executed,true);
  assert.equal(changed.response.result_unknown,false);
  pasteFault='unknown';
  const unknown=await smart(paste);
  assert.equal(unknown.response.result_unknown,true);assert.equal(unknown.response.not_executed,undefined);
  await tick();assert.equal(pastes,7);assert.equal(captures,5);assert.equal(pasteOptions,6);
  knownStyle=false;knownFill=true;pasteFault='';
  const fill=await smart(paste);
  assert.equal(fill.response.clipboard_route,'known-shape-fill');
  assert.equal(fill.response.result.executed,true);
  assert.equal(fill.response.result.command,'shape.pasteFill');
  const terminal=JSON.parse(fill.durable);
  assert.equal(terminal.phase,'completed');
  assert.deepEqual(terminal.captured_target,clipboardTarget);
  assert.deepEqual(terminal.result,fill.response.result);
  assert.equal(terminal.result.selection_context,undefined);
  assert.equal(terminal.layer_context,undefined);
  assert.equal(terminal.result.paint_paste_timing.feedback_prepare_ms,0);
  const persisted=writes.findIndex(w=>w.name==='result-'+fill.id+'.json' && w.value.phase==='completed');
  const published=writes.findIndex(w=>w.name==='probe-response.json' && w.value.id===fill.id);
  assert.ok(persisted>=0 && published>persisted);
  let entered,release;
  const freshContextEntered=new Promise(resolve=>{entered=resolve;});
  const unblockContext=new Promise(resolve=>{release=resolve;});
  beforeFreshContext=()=>{
    const durable=JSON.parse(files.get('result-'+fill.id+'.json'));
    assert.equal(durable.phase,'completed');
    assert.equal(JSON.parse(files.get('probe-response.json')).id,fill.id);
    entered();
    return unblockContext;
  };
  const previousContext=files.get('layer-context.json');
  selection={...selection,session:heartbeat.session,kind:'shape-fill'};
  assert.ok(scheduled.length>0);
  const completion=scheduled.shift()();
  await Promise.race([freshContextEntered,completion.then(()=>assert.fail('Deferred worker did not read a fresh context'))]);
  assert.equal(files.get('layer-context.json'),previousContext,'Both terminal receipts are visible even while fresh context is blocked');
  release();
  await completion;
  beforeFreshContext=null;
  const refreshed=JSON.parse(files.get('layer-context.json'));
  assert.deepEqual({session:refreshed.session,document_id:refreshed.document_id,layer_ids:refreshed.layer_ids,kind:refreshed.kind},
    {session:heartbeat.session,document_id:1,layer_ids:[2],kind:'shape-fill'});
  pasteFault='unknown';
  const unknownFill=await smart(paste);
  assert.equal(unknownFill.response.result_unknown,true);
  assert.equal(unknownFill.response.not_executed,undefined);
  await tick();assert.equal(pastes,9);assert.equal(captures,5);assert.equal(pasteOptions,8);
  pasteFault='';clipboardTarget={...clipboardTarget,layer_ids:[2,3]};
  const multiFill=await smart(paste);
  assert.equal(multiFill.response.result.count,2);
  assert.ok(multiFill.response.result.selection_context);
  assert.equal(multiFill.response.result.paint_paste_timing,undefined);
  clipboardTarget={...clipboardTarget,layer_ids:[2]};
  const effect=await smart({effect_gradient_target:clipboardTarget});
  assert.equal(effect.response.phase,'completed');
  assert.deepEqual(effect.response.effect_gradient,
    {available:false,native_preview:false,diagnostic:{schema:1,route:'multiGet',guard:'layer_effects_missing'}});
  assert.equal(effect.response.token,undefined);
  assert.equal(effect.durable,undefined);
  assert.equal(effectInspects,1);
  const effectWriteRequest={operation:'set_label',command:'gradient.effect',target:clipboardTarget,
    effect_gradient:{revision:'effect-1',gradient:{kind:'gradient',enabled:true}}};
  for(const unknown of [false,true]) {
    effectUnknown=unknown;
    const failed=await smart(effectWriteRequest);
    assert.equal(failed.response.phase,'failed');
    assert.equal(failed.response.result_unknown,unknown);
    assert.deepEqual(failed.response.effect_write_diagnostic,effectWriteDiagnostic);
    assert.deepEqual(JSON.parse(failed.durable).effect_write_diagnostic,effectWriteDiagnostic);
    assert.equal(JSON.parse(failed.durable).result_unknown,unknown);
    assert.equal(failed.response.token,undefined);
    await submit({...effectWriteRequest,id:failed.id,session:heartbeat.session,expires_at_ms:now+5000});
    assert.equal(files.get('result-'+failed.id+'.json'),failed.durable);
  }
  assert.equal(effectWrites,2);
  const splitRequest={operation:'set_label',command:'text.split',target:clipboardTarget,text:{revision:'r',breaks:[2,3]}};
  const split=await smart(splitRequest);
  assert.equal(split.response.phase,'failed');
  assert.equal(split.response.result_unknown,true);
  assert.equal(split.response.not_executed,undefined);
  assert.equal(JSON.parse(split.durable).result_unknown,true);
  await submit({...splitRequest,id:split.id,session:heartbeat.session,expires_at_ms:now+5000});
  assert.equal(splits,1);
  assert.equal(files.get('result-'+split.id+'.json'),split.durable);
  const readTable=async()=>{
    tableLayer=2;tableXmp='';
    const {response}=await smart({text_inspect:true,table_only:true});
    assert.equal(response.text.table_only,true);
    return response.text;
  };
  const cells=(rows,cols)=>Array.from({length:rows},(_,r)=>Array.from({length:cols},(_,c)=>`${r+1}:${c+1}`));
  async function submitTable(anchor,grid) {
    const id=(serial++).toString(16).padStart(32,'0');
    const identity={id,token:'test-token',session:heartbeat.session,operation:'set_label'};
    files.set('text-object-input-'+id+'.json',JSON.stringify({...identity,params:{revision:anchor.revision,cells:grid}}));
    const request={...identity,command:'text.object',target:anchor.target,expires_at_ms:now+5000};
    await submit(request);
    return {request,receipt:JSON.parse(files.get('result-'+id+'.json')),
      prepared:writes.filter(row=>row.name==='legacy-prepared-'+id+'.json')};
  }
  for(const [rows,cols] of [[24,12],[12,8]]){
    const grid=cells(rows,cols),before=tableWrites;
    const result=await submitTable(await readTable(),grid);
    assert.equal(result.receipt.phase,'completed');
    assert.equal(result.receipt.result.verified,true);
    assert.equal(result.prepared.length,1);
    assert.deepEqual(result.prepared[0].value.prepared.source.table,grid);
    assert.equal(tableWrites,before+1);
    await submit(result.request);
    assert.equal(tableWrites,before+1,'The same request must never release a second native table write');
  }
  for(const grid of [cells(25,12),cells(24,13)]){
    const result=await submitTable(await readTable(),grid);
    assert.equal(result.receipt.phase,'failed');assert.equal(result.receipt.result_unknown,false);
    assert.match(result.receipt.error,/表格单元格无效/);
    assert.equal(result.prepared.length,0);
  }
  const anchor=await readTable();
  tableHistory++;
  const changedTable=await submitTable(anchor,cells(24,12));
  assert.equal(changedTable.receipt.phase,'failed');assert.equal(changedTable.receipt.result_unknown,false);
  assert.match(changedTable.receipt.error,/改变/);
  assert.equal(changedTable.prepared.length,0);
  assert.equal(tableWrites,2,'Oversized or stale data must not release a native table write');
  console.log('PASS: network-free startup, token, expiry, operation and duplicate fencing; smart clipboard receipts');
}
async function capabilityMatrix() {
  const manifest=JSON.parse(fs.readFileSync('uxp/offline-probe/manifest.json','utf8'));
  const versions=['24.0','24.0.0','24.0.1','24.0.1.112','23.2.9','23.3.0','23.3.1','23.5.0',
    '23.5.bad','24.1.0','24.2.0','25.0.0','25.5.1','26.0.0','29.0.1','24.0.bad',''];
  for(const host of versions) {
    for(const official of [false,true]) for(const native of [false,true]) for(const modal of [false,true]) {
      const files=new Map();let options;
      const folder={createFile:async name=>({write:async text=>files.set(name,text)})};
      const app={documents:[],activeDocument:null};
      const unused=()=>{throw Error('unexpected host command at startup');};
      const ps={app,core:{...(modal?{executeAsModal:unused}:{}),...(official?{redrawDocument:unused}:{})},
        action:{addNotificationListener(){},...(native?{batchPlay:unused}:{})}};
      vm.runInNewContext(source,{module:{exports:{}},console,Date,setTimeout,clearTimeout,setInterval(){},
        require:name=>name==='photoshop'?ps:name==='uxp'?{host:{version:host},versions:{uxp:'6.3'},storage:{localFileSystem:{
          getDataFolder:async()=>folder,getPluginFolder:async()=>({getEntry:async()=>({read:async()=>JSON.stringify(manifest)})})
        }}}:name==='./labels.js'?((ps,session,settings)=>{options=settings;return {isolationID:()=>undefined,interfacePreferences:async()=>({}),selectionContext:()=>({}),selectionContextFresh:async()=>({})};}):'test-token'});
      await new Promise(resolve=>setImmediate(resolve));
      const heartbeat=JSON.parse(files.get('probe-last.json'));
      const legacy=modal && !official;
      assert.equal(options.gradientMapCommit,modal && native,host);
      // The mock has no gradient-map handler even when the host API is present.
      assert.equal(heartbeat.gradient_map_commit_available,false,host);
      assert.equal(options.legacyPreview,legacy,host);
      assert.equal(options.nativeGradientView,legacy && native,host);
      assert.equal(heartbeat.native_gradient_view_available,legacy && native,host);
      assert.equal(heartbeat.legacy_preview_available,legacy,host);
      assert.equal(heartbeat.document_redraw_available,official,host);
      assert.equal(heartbeat.probe_version,manifest.version);
      assert.equal(files.has('probe-request.json'),false);
    }
  }
  console.log('PASS: API-based native and standalone preview / version-independent admission / actual official API / no startup writes');
}
main().then(capabilityMatrix).catch(error => {console.error(error); process.exitCode = 1;});
