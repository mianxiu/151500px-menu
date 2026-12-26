const assert=require('node:assert/strict');
const fs=require('node:fs');
const vm=require('node:vm');
const source=fs.readFileSync('uxp/offline-probe/labels.js','utf8');
const {createClipboardRoutes,paintClipboardPart}=require('../uxp/offline-probe/src/clipboard.js');

async function run(mode,{shape=true,effects=false,shapeSaved=false,styleSaved=false,part='Paint',last,strokeKind='solidColorLayer',locked=false,changed=false,multi=false,legacyMask=false,reads}={}){
  let captures=0, layerReads=0;
  const layer={id:1,kind:shape?'SOLIDFILL':'PIXEL',allLocked:locked};
  const ids=multi?[1,2]:[1];
  const box={
    ps:{app:{activeDocument:{id:11,mode:'RGB',bitsPerChannel:8,get activeLayers(){
      const live=++layerReads===2 && changed && !multi?[9]:ids;
      return live.map(id=>({...layer,id}));
    }}},
      constants:{LayerKind:{SOLIDFILL:'SOLIDFILL',GRADIENTFILL:'GRADIENTFILL',PATTERNFILL:'PATTERNFILL'},
        DocumentMode:{RGB:'RGB'},BitsPerChannelType:{EIGHT:8,SIXTEEN:16}},
      action:{batchPlay:async commands=>{
        if(commands[0]._obj!=='multiGet'){
          reads?.push('mask');return commands.map(()=>({hasVectorMask:shape}));
        }
        const includeMask=commands[0].extendedReference[0].includes('hasVectorMask');
        reads?.push(includeMask?'effects+mask':'effects');
        return commands.map(command=>({layerID:command._target._ref[0]._id,...(!legacyMask && includeMask?{hasVectorMask:shape}:{}),
          AGMStrokeStyleInfo:shape?{strokeStyleContent:{_obj:strokeKind,color:{red:12}}}:null,
          layerEffects:effects?{_obj:'layerEffects',dropShadow:{}}:{_obj:'layerEffects',scale:100}}));
      }}},
    captureSelection:async()=>({session:'s',document_id:11,active_layer_id:++captures===2 && changed?9:1,layer_ids:ids}),
    paintClipboard:{available:()=>shapeSaved,contents:()=>shapeSaved?{part}:null},caps:{styleClipboard:()=>styleSaved},
  };
  const routes=createClipboardRoutes(box.ps,'s',box.captureSelection,box.paintClipboard,box.caps);
  const saved=last??(shapeSaved?'shape.paste'+part:styleSaved?'pasteStyle':'');
  if(saved)routes.rememberClipboardCopy(saved.replace('paste','copy'),{verified:true,count:1});
  const result=await routes.clipboardOptions(mode);
  return Array.from(result.commands);
}

function smartFixture({shape=true,mask=true,style=false,history=true,nested=false,hostVersion,fillType='solidColorLayer'}={}){
  const stats={reads:0,modal:0,effectCopies:0},lock={protectAll:false,protectComposite:false,protectPosition:false,protectTransparency:false};
  const dom={kind:0,parent:0,lock:0,ancestorLock:0,history:0,selection:0};
  const count=(object,key,counter)=>{
    let value=object[key];
    Object.defineProperty(object,key,{get(){dom[counter]++;return value;},set(next){value=next;}});
  };
  const fillKind=fillType==='gradientLayer'?'GRADIENTFILL':'SOLIDFILL';
  const group={id:9,kind:'GROUP',parent:null},layer={id:1,kind:shape?fillKind:'PIXEL',parent:nested?group:null};
  count(layer,'kind','kind');count(layer,'parent','parent');count(layer,'allLocked','lock');count(group,'allLocked','ancestorLock');
  group.layers=[layer];
  const row={layerID:1,parentLayerID:nested?9:-1,hasVectorMask:mask,layerLocking:lock,
    ...(shape?{adjustment:[fillType==='gradientLayer'?{_obj:fillType,angle:{_unit:'angleUnit',_value:15}}:
      {_obj:fillType,color:{_obj:'RGBColor',red:15,grain:16,blue:17}}]}:{}),
    ...(mask?{AGMStrokeStyleInfo:{_obj:'strokeStyle',strokeStyleContent:{_obj:'solidColorLayer',color:{red:8}}}}:{}),
    ...(style?{layerEffects:{_obj:'layerEffects',dropShadow:{enabled:true}}}:{})};
  const other={id:2,kind:'PIXEL',parent:null};
  const doc={id:11,mode:'RGB',bitsPerChannel:8,layers:[nested?group:layer,other],activeLayers:[layer],
    activeHistoryState:history?{id:81}:null};
  count(doc,'activeHistoryState','history');count(doc,'activeLayers','selection');
  let afterRead,beforeModal,afterEffects,maskReads=0;
  let inModal=false,cancelled=false,effectsResponse={};
  const ps={app:{documents:[doc],activeDocument:doc},constants:{LayerKind:{NORMAL:'PIXEL',GROUP:'GROUP',SOLIDFILL:'SOLIDFILL',GRADIENTFILL:'GRADIENTFILL',PATTERNFILL:'PATTERNFILL'},
    DocumentMode:{RGB:'RGB'},BitsPerChannelType:{EIGHT:8,SIXTEEN:16}},
    core:{executeAsModal:async fn=>{
      stats.modal++;inModal=true;
      const context={get isCancelled(){return cancelled;},hostControl:{suspendHistory(){throw Error('Copy must not open history');}}};
      try {beforeModal?.();return await fn(context);}
      finally {inModal=false;}
    }},
    action:{batchPlay:async commands=>commands.map(d=>{
      if(d._obj==='copyEffects'){
        assert.equal(inModal,true,'Native clipboard copying requires Photoshop modal context');
        stats.effectCopies++;afterEffects?.();return effectsResponse;
      }
      if(d._obj==='get' && d._target[0]._property==='hasVectorMask'){
        maskReads++;assert.ok(doc.activeLayers.some(layer=>layer.id===d._target[1]._id));return {hasVectorMask:row.hasVectorMask};
      }
      if(d._obj==='get' && d._target[0]._property==='layerID')return {layerID:doc.activeLayers[0]?.id};
      assert.equal(d._obj,'multiGet');assert.equal(d._target._ref[0]._id,1);
      stats.reads++;
      const value=Object.fromEntries(d.extendedReference[0].filter(k=>k in row).map(k=>[k,structuredClone(row[k])]));
      if(afterRead)afterRead();return value;
    })}};
  const api=require('../uxp/offline-probe/labels.js')(ps,'s',{hostVersion});
  const request=()=>({expires_at_ms:Date.now()+3000});
  const smart=(payload,lease=request())=>api.clipboardSmartCopy(payload,lease);
  const choose=(view,command,lease)=>smart({cache_token:view.cache_token,target:view.target,command},lease);
  return {api,doc,layer,other,group,stats,row,smart,choose,dom,maskReads:()=>maskReads,
    afterRead:fn=>{afterRead=fn;},beforeModal:fn=>{beforeModal=fn;},afterEffects:fn=>{afterEffects=fn;},
    cancel:()=>{cancelled=true;},effectsResult:value=>{effectsResponse=value;}};
}

async function testSmartCopy(){
  const plain=smartFixture({mask:false});
  const filled=await plain.smart({});
  assert.equal(filled.executed,true);assert.equal(filled.command,'shape.copyFill');assert.equal(filled.verified,true);
  assert.deepEqual(plain.stats,{reads:1,modal:0,effectCopies:0});

  const fixed=smartFixture({style:true});
  const fixedTarget={session:'s',document_id:fixed.doc.id,active_layer_id:fixed.layer.id,layer_ids:[fixed.layer.id]};
  for(const command of ['shape.copyFill','shape.copyStroke','shape.copyStrokeColor','shape.copyPaint']){
    const result=await fixed.smart({command,target:fixedTarget});
    assert.equal(result.command,command);assert.deepEqual(result.target,fixedTarget);assert.equal(result.verified,true);
  }
  assert.deepEqual(fixed.stats,{reads:4,modal:0,effectCopies:0});
  await assert.rejects(fixed.smart({command:'shape.copyFillStyle',target:fixedTarget}),/固定目标复制请求/);
  fixed.doc.activeLayers=[fixed.other];
  await assert.rejects(fixed.smart({command:'shape.copyFill',target:fixedTarget}),/目标已改变/);
  assert.deepEqual(fixed.stats,{reads:4,modal:0,effectCopies:0});

  const styles=smartFixture({shape:false,mask:false,style:true,hostVersion:'24.0.1'});
  const style=await styles.smart({});
  assert.equal(style.command,'copyStyle');assert.equal(style.executed,true);
  assert.deepEqual(styles.stats,{reads:1,modal:1,effectCopies:1});
  assert.equal(styles.dom.selection,4,'Two option reads and the two modal guards');
  assert.equal(styles.dom.history,4,'Eligibility and native copy are fenced by the same history');
  assert.equal(style.copy_timing.route,'cached-style');
  for(const stage of ['options_ms','modal_wait_ms','precheck_ms','native_copy_ms','postcheck_ms'])
    assert.ok(Number.isFinite(style.copy_timing[stage]) && style.copy_timing[stage]>=0,stage);

  for(const command of ['shape.copyFill','shape.copyStroke','shape.copyStrokeColor','shape.copyPaint','shape.copyFillStyle','copyStyle']){
    const f=smartFixture({style:true,nested:true,hostVersion:'24.0.1'}),view=await f.smart({});
    assert.equal(view.executed,undefined);assert.ok(view.cache_token);assert.ok(view.commands.includes(command));
    assert.deepEqual(f.stats,{reads:1,modal:0,effectCopies:0});
    const before={...f.dom},chosen=await f.choose(view,command);
    assert.equal(chosen.command,command);assert.equal(chosen.executed,true);assert.equal(chosen.verified,true);
    const native=command==='copyStyle'||command==='shape.copyFillStyle'?1:0;
    assert.deepEqual(f.stats,{reads:1,modal:native,effectCopies:native},'A cached choice never repeats the source descriptor read');
    if(command.startsWith('shape.copy')){
      const guards=command==='shape.copyFillStyle'?3:1;
      for(const field of Object.keys(before))
        assert.equal(f.dom[field]-before[field],guards,'Unexpected host reads of '+field+' for '+command);
      assert.equal(chosen.copy_timing.route,'cached');assert.equal(chosen.copy_timing.checks,guards);
      assert.ok(chosen.copy_timing.total_ms>=chosen.copy_timing.guard_ms);
    }else{
      assert.equal(f.dom.selection-before.selection,2);
      assert.equal(f.dom.history-before.history,2);
      assert.equal(chosen.copy_timing.route,'cached-style');
      assert.equal(chosen.copy_timing.options_ms,0,'Cached choices do not repeat eligibility reads');
    }
    await assert.rejects(f.choose(view,command),/过期/);
  }
  for(const change of ['history','document','layer','kind','lock','ancestor','parent','requested-target','offered-command','ttl']){
    const f=smartFixture({nested:true}),view=await f.smart({}),now=Date.now;
    if(change==='history')f.doc.activeHistoryState={id:82};
    if(change==='document')f.doc.id=12;
    if(change==='layer')f.doc.activeLayers=[f.other];
    if(change==='kind')f.layer.kind='GRADIENTFILL';
    if(change==='lock')f.layer.allLocked=true;
    if(change==='ancestor')f.group.allLocked=true;
    if(change==='parent')f.layer.parent={id:15,parent:null};
    if(change==='requested-target')view.target={...view.target,session:'old'};
    if(change==='ttl'){const future=now()+10001;Date.now=()=>future;}
    try {
      await assert.rejects(f.choose(view,change==='offered-command'?'shape.copyFillStyle':'shape.copyPaint'),/改变|已锁定|过期/);
    }finally{Date.now=now;}
    assert.deepEqual(f.stats,{reads:1,modal:0,effectCopies:0});
  }
  for(const moved of [false,true]){
    const f=smartFixture({nested:true});delete f.row.parentLayerID;
    const view=await f.smart({});
    if(moved){
      f.layer.parent={id:15,parent:null};
      await assert.rejects(f.choose(view,'shape.copyFill'),/父组已改变/);
    }else{
      const chosen=await f.choose(view,'shape.copyFill');
      assert.equal(chosen.verified,true);assert.equal(chosen.copy_timing.route,'cached');
      assert.equal(chosen.copy_timing.checks,1);
    }
    assert.deepEqual(f.stats,{reads:1,modal:0,effectCopies:0});
  }
  for(const moment of ['beforeModal','afterEffects']){
    const f=smartFixture({style:true,nested:true}),view=await f.smart({});
    f[moment](()=>{f.group.allLocked=true;});
    await assert.rejects(f.choose(view,'shape.copyFillStyle'),/已锁定/);
    assert.equal(f.api.paintClipboardAvailable(),false);
    assert.deepEqual(f.stats,{reads:1,modal:1,effectCopies:moment==='afterEffects'?1:0});
  }
  for(const field of ['adjustment','layerLocking']){
    const f=smartFixture({style:true}),full=structuredClone(f.row[field]);
    delete f.row[field];
    const view=await f.smart({});
    f.row[field]=full;
    const chosen=await f.choose(view,'shape.copyFill');
    assert.equal(chosen.verified,true);assert.equal(chosen.copy_timing.route,'fixed-read');
    assert.deepEqual(f.stats,{reads:2,modal:0,effectCopies:0});
  }
  const changed=smartFixture();changed.afterRead(()=>{changed.doc.activeHistoryState={id:82};});
  await assert.rejects(changed.smart({}),/历史已改变/);
  assert.deepEqual(changed.stats,{reads:1,modal:0,effectCopies:0});
  const repeated=smartFixture(),previous=await repeated.smart({}),latest=await repeated.smart({});
  await assert.rejects(repeated.choose(previous,'shape.copyPaint'),/过期/);
  assert.equal((await repeated.choose(latest,'shape.copyPaint')).verified,true);
  assert.deepEqual(repeated.stats,{reads:2,modal:0,effectCopies:0});
  const legacy=smartFixture({history:false,mask:false});
  assert.equal((await legacy.smart({})).verified,true);
  assert.deepEqual(legacy.stats,{reads:2,modal:0,effectCopies:0},'A host without history proof uses fresh copy reads');

  const styleSource=smartFixture({hostVersion:'24.0.1.112',style:true});
  assert.equal(styleSource.api.hasKnownStyleClipboard(),false);
  await styleSource.choose(await styleSource.smart({}),'copyStyle');
  assert.equal(styleSource.api.hasKnownStyleClipboard(),true);
  const offered=await styleSource.smart({});
  assert.equal(styleSource.api.hasKnownStyleClipboard(),true,'Offering the chooser does not change the last successful copy');
  await styleSource.choose(offered,'shape.copyFill');
  assert.equal(styleSource.api.hasKnownStyleClipboard(),false);
  for(const hostVersion of ['23.3.0','24.1.0']){
    const old=smartFixture({hostVersion,shape:false,mask:false,style:true});
    const style=await old.smart({});
    assert.equal(style.command,'copyStyle');assert.equal(style.copy_timing.route,'cached-style');
    assert.equal(old.dom.selection,4,'The same history proof requires the same modal guards');
    assert.equal(old.api.hasKnownStyleClipboard(),true);
  }
}

async function testCachedStyleGuards(){
  for(const phase of ['beforeModal','afterEffects']){
    for(const fault of ['document','layer','multi','history','request','choice','cancel']){
      const f=smartFixture({hostVersion:'24.0.1',style:true});
      const now=Date.now;let current=now();
      Date.now=()=>current;
      try {
        const view=await f.smart({});
        const lease={expires_at_ms:current+(fault==='choice'?20000:3000)};
        f[phase](()=>{
          if(fault==='document')f.doc.id=12;
          if(fault==='layer')f.doc.activeLayers=[f.other];
          if(fault==='multi')f.doc.activeLayers=[f.layer,f.other];
          if(fault==='history')f.doc.activeHistoryState={id:82};
          if(fault==='request')current+=3001;
          if(fault==='choice')current+=10001;
          if(fault==='cancel')f.cancel();
        });
        await assert.rejects(f.choose(view,'copyStyle',lease),/改变|过期|expired/,phase+' '+fault);
        assert.equal(f.api.hasKnownStyleClipboard(),false,'A failed copy never records confirmed style');
        assert.deepEqual(f.stats,{reads:1,modal:1,effectCopies:phase==='afterEffects'?1:0});
        await assert.rejects(f.choose(view,'copyStyle'),/过期/,'A rejected choice is still consumed');
      }finally{Date.now=now;}
    }
  }
  const nativeCancel=smartFixture({hostVersion:'24.0.1',shape:false,mask:false,style:true});
  nativeCancel.effectsResult({_obj:'error',result:-128});
  const cancelled=await nativeCancel.smart({});
  assert.equal(cancelled.verified,true);assert.equal(cancelled.cancelled,true);assert.equal(cancelled.count,0);
  assert.equal(nativeCancel.api.hasKnownStyleClipboard(),false);

  const noHistory=smartFixture({hostVersion:'24.0.1',shape:false,mask:false,style:true,history:false});
  const fixed=await noHistory.smart({});
  assert.equal(fixed.command,'copyStyle');assert.equal(fixed.copy_timing,undefined);
  assert.deepEqual(noHistory.stats,{reads:2,modal:1,effectCopies:1},'Missing history requires the existing fixed-target path');

  const direct=smartFixture({hostVersion:'24.0.1',shape:false,mask:false,style:true});
  const target={session:'s',document_id:direct.doc.id,active_layer_id:direct.layer.id,layer_ids:[direct.layer.id]};
  const copied=await direct.api.setLabel({command:'copyStyle',target,expires_at_ms:Date.now()+3000});
  assert.equal(copied.verified,true);assert.equal(copied.copy_timing,undefined);
  assert.deepEqual(direct.stats,{reads:1,modal:1,effectCopies:1},'Explicit style copy keeps its original fixed-target path');
}

async function testKnownFillBinding(){
  const bind=fixture=>fixture.api.clipboardOptions('paste',false,{preferKnownFill:true});
  for(const [mask,fillType,differentKind] of [[true,'gradientLayer','SOLIDFILL'],[false,'solidColorLayer','GRADIENTFILL']]){
    const f=smartFixture({hostVersion:'24.0.1',nested:true,mask,fillType});
    assert.equal((await bind(f)).route,undefined,'No confirmed fill copy');
    const copied=await f.smart({});
    if(mask)await f.choose(copied,'shape.copyFill');
    else assert.equal(copied.command,'shape.copyFill');
    f.doc.bitsPerChannel=16;
    const direct=await bind(f);
    assert.equal(direct.route,'known-shape-fill');
    assert.deepEqual(direct.target,{session:'s',document_id:11,active_layer_id:1,layer_ids:[1]});
    assert.deepEqual(direct.commands,['shape.pasteFill']);
    assert.equal(f.maskReads(),0);
    const inspected=await f.api.clipboardOptions('paste');
    assert.deepEqual(inspected.commands,direct.commands);assert.equal(inspected.route,undefined);
    assert.equal(f.maskReads(),1,'The read-only options API remains the generic inspector');
    f.group.allLocked=true;
    assert.deepEqual((await bind(f)).commands,[]);
    f.group.allLocked=false;f.layer.positionLocked=true;
    assert.deepEqual((await bind(f)).commands,[]);
    f.layer.positionLocked=false;f.doc.bitsPerChannel=32;
    assert.deepEqual((await bind(f)).commands,[]);
    f.doc.bitsPerChannel=8;f.doc.mode='CMYK';
    assert.deepEqual((await bind(f)).commands,[]);
    f.doc.mode='RGB';f.layer.kind=differentKind;
    const otherKind=await bind(f);
    assert.equal(otherKind.route,undefined);
    assert.deepEqual(otherKind.commands,mask?['shape.pasteFill']:[]);
    assert.equal(f.maskReads(),2,'Cross-type targets still need a vector mask proof');
  }
  const multi=smartFixture({hostVersion:'24.0.1',mask:false});
  await multi.smart({});
  multi.doc.activeLayers=[multi.layer,{...multi.layer,id:3}];
  const multiBinding=await bind(multi);
  assert.equal(multiBinding.route,undefined);
  assert.deepEqual(multiBinding.target.layer_ids,[1,3]);
  const otherHost=smartFixture({hostVersion:'24.2.0',mask:false});
  await otherHost.smart({});
  assert.equal((await bind(otherHost)).route,'known-shape-fill');
  assert.equal(otherHost.maskReads(),0);
}

async function testDirectCopyModes(){
  // Shape layer WITH layer effects: Caps+D, Caps+C, Caps+D+C all execute directly with zero chooser popup.
  const f=smartFixture({hostVersion:'24.0.1',shape:true,mask:true,style:true});
  const fill=await f.smart({direct:'shape.copyFill'});
  assert.equal(fill.executed,true);assert.equal(fill.command,'shape.copyFill');assert.equal(fill.last_paste_command,'shape.pasteFill');
  assert.deepEqual((await f.api.clipboardOptions('paste')).commands,['shape.pasteFill']);

  const style=await f.smart({direct:'copyStyle'});
  assert.equal(style.executed,true);assert.equal(style.command,'copyStyle');assert.equal(style.last_paste_command,'pasteStyle');
  assert.deepEqual((await f.api.clipboardOptions('paste')).commands,['pasteStyle']);

  const both=await f.smart({direct:'shape.copyFillStyle'});
  assert.equal(both.executed,true);assert.equal(both.command,'shape.copyFillStyle');assert.equal(both.last_paste_command,'shape.pasteFillStyle');
  assert.deepEqual((await f.api.clipboardOptions('paste')).commands,['shape.pasteFillStyle']);

  // Shape layer WITHOUT effects: direct copyStyle returns empty commands without popup.
  const noStyle=smartFixture({hostVersion:'24.0.1',shape:true,mask:true,style:false});
  const missed=await noStyle.smart({direct:'copyStyle'});
  assert.equal(Boolean(missed.executed),false);assert.deepEqual(missed.commands,[]);
}

(async()=>{
  assert.deepEqual(await run('copy'),['shape.copyFill','shape.copyPaint','shape.copyStroke','shape.copyStrokeColor']);
  assert.deepEqual(await run('copy',{shape:false,effects:true}),['copyStyle']);
  assert.deepEqual(await run('copy',{effects:true}),['shape.copyFill','copyStyle','shape.copyFillStyle','shape.copyPaint','shape.copyStroke','shape.copyStrokeColor']);
  const combined=[],fallback=[];
  assert.deepEqual(await run('copy',{effects:true,reads:combined}),['shape.copyFill','copyStyle','shape.copyFillStyle','shape.copyPaint','shape.copyStroke','shape.copyStrokeColor']);
  assert.deepEqual(combined,['effects+mask']);
  assert.deepEqual(await run('copy',{effects:true,legacyMask:true,reads:fallback}),['shape.copyFill','copyStyle','shape.copyFillStyle','shape.copyPaint','shape.copyStroke','shape.copyStrokeColor']);
  assert.deepEqual(fallback,['effects+mask','mask']);
  assert.deepEqual(await run('copy',{effects:true,locked:true}),['copyStyle']);
  assert.deepEqual(await run('copy',{shape:false}),[]);
  assert.deepEqual(await run('copy',{multi:true,effects:true}),[]);
  assert.deepEqual(await run('paste',{shapeSaved:true}),['shape.pastePaint']);
  assert.deepEqual(await run('paste',{shapeSaved:true,styleSaved:true,multi:true}),['shape.pastePaint']);
  assert.deepEqual(await run('paste',{shape:false,shapeSaved:true,styleSaved:true}),[]);
  assert.deepEqual(await run('paste',{locked:true,shapeSaved:true,styleSaved:true}),[]);
  await assert.rejects(run('copy',{changed:true}),/目标已改变/);
  await assert.rejects(run('paste',{changed:true,multi:true,shapeSaved:true}),/目标已改变/);
  assert.deepEqual(await run('paste',{shapeSaved:true,part:'StrokeColor'}),['shape.pasteStrokeColor']);
  assert.deepEqual(await run('paste',{shapeSaved:true,part:'StrokeColor',strokeKind:'gradientLayer'}),[]);
  assert.deepEqual(await run('paste',{shapeSaved:true,styleSaved:true,last:'pasteStyle'}),['pasteStyle']);
  assert.deepEqual(await run('paste',{shapeSaved:true,styleSaved:true,part:'FillStyle'}),['shape.pasteFillStyle']);
  const dispatch=source.slice(source.indexOf('  async function setLabel('),source.indexOf("    if(request.command==='shape.paint'"));
  const state={paintClipboardPart,caps:{commands:['copyStyle'],styleClipboard:()=>true,execute:async()=>({verified:true,count:1})},
    paintClipboard:{available:()=>true,contents:()=>({part:'Stroke'}),execute:async()=>({verified:true,count:1})}};
  const {doc}=smartFixture();
  const ps={app:{activeDocument:doc},constants:{LayerKind:{SOLIDFILL:'SOLIDFILL'},DocumentMode:{RGB:'RGB'},
    BitsPerChannelType:{EIGHT:8,SIXTEEN:16}},action:{batchPlay:async()=>[{hasVectorMask:true}]}};
  Object.assign(state,createClipboardRoutes(ps,'s',null,state.paintClipboard,state.caps));
  vm.runInNewContext(dispatch+'} this.dispatch=setLabel',state);
  const options=async()=>((await state.clipboardOptions('paste')).commands);
  await state.dispatch({command:'copyStyle'});assert.deepEqual(await options(),['pasteStyle']);
  await state.dispatch({command:'shape.copyStroke'});assert.deepEqual(await options(),['shape.pasteStroke']);
  state.caps.execute=async()=>({verified:true,cancelled:true,count:0});
  await state.dispatch({command:'copyStyle'});assert.deepEqual(await options(),['shape.pasteStroke']);
  state.caps.execute=async()=>{throw Error('copy failed')};
  await assert.rejects(state.dispatch({command:'copyStyle'}));assert.deepEqual(await options(),['shape.pasteStroke']);
  await testSmartCopy();
  await testCachedStyleGuards();
  await testKnownFillBinding();
  await testDirectCopyModes();
  console.log('PASS Caps clipboard: direct/choice, single descriptor, native style, expiry, changed target/history/locks, and one-shot cache');
})().catch(error=>{console.error(error);process.exit(1);});
