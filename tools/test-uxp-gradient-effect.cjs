const assert=require('node:assert/strict');
const fs=require('node:fs');
const vm=require('node:vm');
const createLabels=require('../uxp/offline-probe/labels.js');
const {effectPayload}=require('../uxp/offline-probe/src/core.js');

const unit=(name,value)=>({_unit:name,_value:value});
const enumeration=(name,value)=>({_enum:name,_value:value});
const color=red=>({_obj:'RGBColor',red,grain:100,blue:175});
const stop=(location,red)=>({_obj:'colorStop',color:color(red),location,midpoint:50,
  type:enumeration('colorStopType','userStop')});
const transparency=(location,value)=>({_obj:'transferSpec',location,midpoint:50,opacity:unit('percentUnit',value)});
const clone=structuredClone;

for(const key of ['innerShadowMulti','dropShadowMulti']){
  const slot={enabled:false,present:false,transferSpec:{_obj:'shapeCurveType',name:'线性'}};
  assert.equal(effectPayload({[key]:[slot]})[key],undefined);
  for(const change of [{present:true},{enabled:true},{transferSpec:{name:'线性',curve:[]}},{transferSpec:{name:'Private'}}]){
    const list=[{...slot,...change}];
    assert.equal(effectPayload({[key]:list})[key],list);
  }
}
for(const key of ['solidFillMulti','frameFXMulti']){
  const slot={enabled:false,present:false};
  assert.equal(effectPayload({[key]:[slot]})[key],undefined);
  assert.equal(effectPayload({[key]:[{enabled:false,present:true}]})[key].length,1);
}

function fixture(historyIds=[88,89,90]) {
  const anchor={id:9,name:'Paint',isBackgroundLayer:false},sibling={id:10};
  const parent={id:8,layers:[anchor,sibling]};anchor.parent=parent;
  const doc={id:7,activeLayers:[anchor],name:'Fixture.psd',layers:[parent],mode:'RGBColor',bitsPerChannel:8,
    activeHistoryState:{id:90},historyStates:historyIds.map(id=>({id}))};
  const app={documents:[doc],activeDocument:doc};
  let native={layerID:9,layerKind:4,layerFXVisible:true,hasVectorMask:true,layerLocking:{protectAll:false},
    adjustment:[{_obj:'solidColorLayer',color:color(10)}],AGMStrokeStyleInfo:{strokeEnabled:true},
    layerEffects:{_obj:'layerEffects',masterFXSwitch:true,scale:unit('percentUnit',100),dropShadow:{angle:12},
      gradientFill:{_obj:'gradientFill',enabled:true,present:true,opacity:unit('percentUnit',87),
        mode:enumeration('blendMode','multiply'),type:enumeration('gradientType','linear'),
        angle:unit('angleUnit',15),scale:unit('percentUnit',100),offset:{_obj:'paint',horizontal:unit('percentUnit',7)},
        gradient:{_obj:'gradientClassEvent',name:'Original',gradientForm:enumeration('gradientForm','customStops'),
          interfaceIconFrameDimmed:4096,colors:[stop(0,30),stop(4096,240)],
          transparency:[transparency(0,100),transparency(4096,41)]}}}};
  let suspended=null;
  const events=[],propertyReads=[],flags={};
  const ps={app,constants:{DocumentMode:{RGB:'RGBColor'},BitsPerChannelType:{EIGHT:8,SIXTEEN:16}},action:{async batchPlay(descriptors,options={}) {
    if(options.synchronousExecution){
      assert.ok(suspended);
      assert.equal(descriptors.length,1);
      assert.ok(['get','multiGet'].includes(descriptors[0]._obj));
      if(descriptors[0]._obj==='multiGet')flags.previewReads=(flags.previewReads || 0)+1;
    }
    if(descriptors[0]._obj==='set' && ps.core.redrawDocument)assert.notEqual(options.immediateRedraw,true);
    if(descriptors.length===2 && descriptors[0]._obj==='set' && descriptors[1]._obj==='multiGet'){
      assert.equal(options.immediateRedraw,false);
      assert.equal(options.synchronousExecution,undefined);
      assert.deepEqual(descriptors[1].extendedReference,[['layerID','layerEffects','hasVectorMask',
        'AGMStrokeStyleInfo','adjustment','layerFXVisible','layerLocking','layerKind']]);
      flags.pairs=(flags.pairs || 0)+1;
      const [written]=await this.batchPlay([descriptors[0]]);
      switch(flags.pairFault){
        case 'lost':throw Error('lost batch');
        case 'missing':return [written];
        case 'rejected':return [{_obj:'error',message:'rejected set'},clone(native)];
        case 'fallback':return [written,{_obj:'error',message:'read unsupported'}];
      }
      const [observed]=await this.batchPlay([descriptors[1]]);
      if(flags.pairFault==='wrong')observed.layerID=777;
      if(flags.pairFault==='invalid')observed.layerEffects=[];
      if(flags.pairFault==='unrelated')observed.layerEffects.dropShadow.angle+=1;
      return [written,observed];
    }
    if(descriptors[0]._obj==='make'){
      assert.ok(suspended && native.hasVectorMask===false);
      const [make,change,remove]=descriptors;
      assert.equal(make.at._value,'vectorMask');
      assert.equal(make.using._value,'revealAll');
      assert.equal(remove._obj,'delete');
      assert.deepEqual(remove._target,[make.at]);
      assert.equal(change.to._obj,'shapeStyle');
      native.adjustment=[clone(change.to.fillContents)];
      if(flags.maskLeft)native.hasVectorMask=true;
      events.push('solid');
      return [{},{},{}];
    }
    if(descriptors.length===2 && descriptors.every(d=>d._obj==='set')){
      if(descriptors[0]._target[0]._ref==='contentLayer'){
        assert.ok(suspended);
        native.adjustment=[clone(descriptors[0].to.fillContents || descriptors[0].to)];
        events.push('solid');
        return [{},...await this.batchPlay([descriptors[1]])];
      }
      flags.renameBatch=descriptors.map(d=>d.to.gradientFill.opacity._value);
      return [...await this.batchPlay([descriptors[0]]),...await this.batchPlay([descriptors[1]])];
    }
    const [d]=descriptors;
    if(events.includes('rollback') && flags.rollbackReadBusy && ['multiGet','get'].includes(d._obj)){
      flags.rollbackReadBusy--;
      throw Error('temporary read failure');
    }
    if(d._obj==='multiGet'){
      assert.deepEqual(d._target._ref,[{_ref:'layer',_id:9},{_ref:'document',_id:7}]);
      if(d.extendedReference[0].length===3)return [clone(native)];
      assert.ok(['adjustment','layerFXVisible','layerLocking','layerKind'].every(key=>d.extendedReference[0].includes(key)));
      if(flags.compat)return [{_obj:'error'}];
      if(flags.historyReadRace)doc.activeHistoryState.id++;
      const row=clone(native);
      if(flags.missingEffects)delete row.layerEffects;
      return [row];
    }
    if(d._obj==='get' && d._target[0]._ref==='property'){
      const keys=descriptors.map(command=>command._target[0]._property);
      if(keys[0]==='layerID'){
        flags.redrawReads=(flags.redrawReads || 0)+1;
        return [{layerID:native.layerID}];
      }
      if(keys[0]==='layerKind')return keys.map(key=>({[key]:clone(native[key])}));
      assert.deepEqual(keys,['layerEffects','layerFXVisible']);
      for(const command of descriptors)
        assert.deepEqual(command._target.slice(1),[{_ref:'layer',_id:9},{_ref:'document',_id:7}]);
      propertyReads.push(keys);
      if(flags.historyPropertyRace)doc.activeHistoryState.id++;
      if(flags.selectionPropertyRace)doc.activeLayers.push(sibling);
      if(flags.propertyFailure)throw Error('never-return-private-file.ai');
      return keys.map(key=>({[key]:native[key]===undefined?undefined:clone(native[key])}));
    }
    if(d._obj==='get')return [{...clone(native),transient:Math.random()}];
    assert.equal(d._obj,'set');
    assert.deepEqual(d._target,[{_ref:'property',_property:'layerEffects'},{_ref:'layer',_id:9},{_ref:'document',_id:7}]);
    assert.deepEqual(d._options,{dialogOptions:'dontDisplay'});
    assert.equal(d.to._obj,'layerEffects');
    assert.ok(suspended);
    const originalEffects=native.layerEffects;
    events.push('set');native.layerEffects=clone(d.to);
    flags.afterSet?.(d.to,native.layerEffects);
    if(flags.roundOverlayOpacity)for(const item of native.layerEffects.gradientFillMulti)
      item.opacity._value=Math.round(item.opacity._value);
    if(flags.readShadow)flags.readShadow(native.layerEffects.dropShadow);
    if(flags.siblingChanged)native.layerEffects.gradientFillMulti[1].opacity._value=17;
    if(flags.deriveVisibility)native.layerFXVisible=native.layerEffects.gradientFill.enabled;
    if(flags.newStyle){
      native.layerFXVisible=!!native.layerEffects.gradientFill;
      if(native.layerFXVisible)native.layerEffects.gradientFill.gradient.name='Native default';
    }
    if(Object.hasOwn(originalEffects || {},'_obj'))native.layerEffects._obj=originalEffects._obj;
    else delete native.layerEffects._obj;
    if(flags.storedAngle!==undefined)native.layerEffects.gradientFill.angle._value=flags.storedAngle;
    if(flags.styleChanged)native.layerEffects.gradientFill.mode._value='normal';
    if(flags.shadowsChanged) {
      native.layerEffects.dropShadow.color.red+=0.0000001;
      native.layerEffects.dropShadow.opacity._unit='private-unknown-unit';
      native.layerEffects.dropShadow.privateContourData='private-contour-content';
      native.layerEffects.innerShadowMulti[1].distance._value+=.5;
      native.layerEffects.innerShadowMulti[1].transferSpec.name='private-contour-name';
      native.layerEffects.innerShadowMulti.pop();
    }
    if(flags.paintChanged)native.layerEffects.gradientFill.gradient.colors[1].color.red=57;
    if(flags.guardChanged)native.layerFXVisible=false;
    if(flags.privateChanged)native.layerEffects['private-arbitrary-field.psd']='PRIVATE_UNRELATED_TEXT';
    if(flags.fillChanged)native.adjustment[0].color.red+=1;
    if(flags.reject)return [{_obj:'error',message:'native error'}];
    return [{}];
  }},core:{async executeAsModal(fn) {
    const hostControl={async suspendHistory({documentID}) {
      assert.equal(documentID,7);
      assert.equal(suspended,null);suspended={layer:clone(native),history:doc.activeHistoryState.id};
      events.push('suspend');return 42;
    },async resumeHistory(id,commit) {
      assert.equal(id,42);assert.ok(suspended);
      events.push(commit?'commit':'rollback');
      if(commit) {
        const index=doc.historyStates.findIndex(state=>state.id===suspended.history);
        const newId=Math.max(...doc.historyStates.map(state=>state.id))+1;
        doc.historyStates=[...doc.historyStates.slice(0,index+1),{id:newId}];
        doc.activeHistoryState.id=newId;
        flags.afterCommit?.(doc);
        if(flags.commitLost)throw Error('history acknowledgement lost');
      } else {
        if(flags.rollbackLost)throw Error('history acknowledgement lost');
        if(!flags.rollbackIncomplete)native=suspended.layer;
        if(flags.rollbackHistoryLost)doc.activeHistoryState.id++;
        if(flags.rollbackRedoAdded)doc.historyStates.push({id:999});
      }
      suspended=null;
    }};
    try {
      return await fn({hostControl,get isCancelled(){return flags.cancelNow || flags.cancelAfterWrite && events.includes('set');}});
    } catch(error) {
      const hostError=Error(error.message);
      throw flags.frozenModalError?Object.freeze(hostError):hostError;
    }
  }}};
  const labels=createLabels(ps,'test'),target={session:'test',document_id:7,active_layer_id:9,layer_ids:[9]};
  return {ps,flags,app,doc,anchor,sibling,parent,events,propertyReads,target,labels,native:()=>native,
    read:()=>labels.observeEffectGradient(target),
    write:(observed,gradient=observed.gradient,options={},io=null)=>labels.setLabel({command:'gradient.effect',
      target,expires_at_ms:Date.now()+5000,effect_gradient:{revision:observed.revision,gradient},...options},io)};
}

async function verifyDurableReceipt(rollbackLost,live=false,route='folder') {
  const f=fixture(),files=new Map(),phases=[],progress=[],frames=[];
  const creates=new Map();
  let pathReads=0,entryReads=0,statusAttempts=0,readPacket;
  const held=route==='held',decoded=[];
  const pulseFault=route==='slow-pulse' || route==='failed-pulse';
  const combined=route==='combined' || route==='combined-lost' || pulseFault;
  let pulses=0,readsDuringPulse=0,completedDuringPulse=false;
  const lost=route==='lost' || route==='combined-lost';
  f.flags.shadowsChanged=!live;
  if(live)f.ps.core.redrawDocument=async()=>{};
  f.native().layerEffects.dropShadow={_obj:'dropShadow',color:{...color(17),red:17.125},
    opacity:unit('percentUnit',48)};
  f.native().layerEffects.innerShadowMulti=Array.from({length:9},()=>({_obj:'innerShadow',enabled:false,
    distance:unit('pixelsUnit',14),transferSpec:{_obj:'shapeCurveType',name:'private-original-curve'}}));
  f.flags.frozenModalError=true;
  f.flags.rollbackLost=rollbackLost;
  f.ps.action.addNotificationListener=()=>{};
  const manifest=JSON.stringify(require('../uxp/offline-probe/manifest.json'));
  const token='mock-grfl-mailbox';
  const folder={
    createFile:async name=>{
      creates.set(name,(creates.get(name)||0)+1);
      return {write:async text=>{
        if(pulseFault && name==='probe-last.json' && JSON.parse(text).reason==='mask-preview'){
          pulses++;
          if(route==='slow-pulse')await new Promise(resolve=>setImmediate(resolve));
          readsDuringPulse=pathReads;
          completedDuringPulse=f.events.includes('rollback');
          if(route==='failed-pulse' && pulses===1)throw Error('Heartbeat storage unavailable');
        }
        if(name.startsWith('mask-preview-status-') ||
           combined && name.startsWith('preview-progress-') && JSON.parse(text).stage==='ready'){
          statusAttempts++;
          if(lost && statusAttempts===2)throw Error('Frame receipt unavailable');
          frames.push(JSON.parse(text));
          // A blocked pulse coincides with cancel. Fail the other one
          // two edits earlier to check the retry rate across rapid reads.
          if(pulseFault && frames.length===(route==='slow-pulse'?4:2))now+=1100;
        }
        files.set(name,text);
        if(name.startsWith('result-'))phases.push(JSON.parse(text).phase);
        if(name.startsWith('preview-progress-'))progress.push(JSON.parse(text));
      }};
    },
    getEntry:async name=>{
      if(!files.has(name))throw Error('Missing mock entry');
      return {read:async()=>files.get(name)};
    }
  };
  const uxp={host:{version:live?'25.5.1':'24.0.1'},storage:{localFileSystem:{
    getDataFolder:async()=>folder,
    getPluginFolder:async()=>({getEntry:async()=>({read:async()=>manifest})})
  }}};
  const environment={module:{exports:{}},console,Date,setTimeout:()=>null,clearTimeout:()=>{},setInterval:()=>{},
    require:name=>{
      if(name==='photoshop')return f.ps;
      if(name==='uxp')return uxp;
      if(name==='fs' && live && route!=='folder')return {readFile:async(path,options)=>{
        if(path==='plugin-data:/probe-request.json')return files.get('probe-request.json');
        pathReads++;
        assert.equal(path,'plugin-data:/mask-preview-'+'2'.repeat(32)+'.json');
        assert.equal(options.encoding,'utf-8');
        if(route==='fallback' && pathReads===2)throw Error('Host cannot open replaced path');
        return readPacket();
      }};
      if(name==='./labels.js')return createLabels;
      assert.equal(name,'./probe-config.js');
      return token;
    }};
  if(held)environment.JSON={stringify:JSON.stringify,parse(text){
    const packet=JSON.parse(text);
    if(packet.phase==='preview' && packet.paint)decoded.push(packet.seq);
    return packet;
  }};
  let now=Date.now();
  if(live)environment.Date=class extends Date { static now(){return now;} };
  const source=fs.readFileSync(require.resolve('../uxp/offline-probe/main.js'),'utf8');
  vm.runInNewContext(source,environment);
  await new Promise(resolve=>setImmediate(resolve));
  const {session}=JSON.parse(files.get('probe-last.json'));
  const target={...f.target,session},before=clone(f.native());
  async function submit(request) {
    files.set('probe-request.json',JSON.stringify({...request,token,session,expires_at_ms:Date.now()+5000}));
    await environment.module.exports.commands.probe();
    return JSON.parse(files.get('probe-response.json'));
  }
  const inspection=await submit({id:'grfl-observation',operation:'inspect',effect_gradient_target:target,effect_stack_v1:live});
  assert.equal(inspection.effect_gradient.available,true);
  const {revision,gradient}=inspection.effect_gradient;
  if(live){
    const id='2'.repeat(32);
    const paint={revision,fill:gradient,stroke:{kind:'solid',enabled:false,width:0,rgb:[0,0,0]}};
    const oldRead=folder.getEntry;
    let seq=0,previous;
    readPacket=()=>{
      if(held && pathReads>=2 && pathReads<=7){
        // Even the same sequence may carry a renewed lease. It must
        // traverse the parser again, including the packet identity checks.
        if(pathReads===5)previous=JSON.stringify({...JSON.parse(previous),lease_until_ms:now+4050});
        return previous;
      }
      if(++seq>5)throw Error('unexpected preview read');
      if(seq===3)now+=150; // A slow edit must still publish progress.
      const fill=clone(gradient);
      fill.options.angle=30+seq;
      const packet={id,session,token,seq,phase:seq===5?'cancel':'preview',lease_until_ms:(pulseFault?Date.now():now)+4000,
        paint:{...paint,fill,effect_stack:[{...inspection.effect_gradient.stack[0],gradient:fill}]}};
      return previous=JSON.stringify(packet);
    };
    folder.getEntry=async name=>{
      if(name!=='mask-preview-'+id+'.json')return oldRead(name);
      entryReads++;
      return {read:async()=>readPacket()};
    };
    const result=await submit({id,operation:'set_label',command:'shape.preview',target,paint,effect_stack_v1:true,effect_index:0,
      ...(combined?{effect_progress_v1:true}:{})});
    if(pulseFault){
      await new Promise(resolve=>setImmediate(resolve));
      assert.equal(pulses,1,'do not retry heartbeat storage for each control read');
      if(route==='slow-pulse'){
        assert.equal(readsDuringPulse,5,'a slow heartbeat must not hold the cancellation packet');
        assert.equal(completedDuringPulse,true,'rollback must not wait for heartbeat storage');
      }
      assert.equal(result.result.preview.reason,'cancel');
      assert.deepEqual(f.events,['suspend','set','set','set','set','rollback']);
      await environment.module.exports.commands.probe();
      assert.equal(JSON.parse(files.get('probe-last.json')).phase,'ready','a late pulse cannot defer the post-preview refresh');
    }
    assert.equal(creates.get('mask-preview-status-'+id+'.json') || 0,combined?0:1);
    assert.equal(creates.get('preview-progress-'+id+'.json'),1);
    if(combined)for(const frame of frames){
      assert.ok(frame.token===token && frame.frame===frame.seq && frame.stage==='ready');
      assert.equal(frame.updates,frame.seq);
      assert.ok(!('fill' in frame) && !('stroke' in frame));
      assert.ok(Buffer.byteLength(JSON.stringify(frame))<=4096);
    }
    if(lost){
      assert.equal(result.phase,'failed');
      assert.match(result.error,/Frame receipt unavailable/);
      assert.equal(statusAttempts,2);
      assert.deepEqual(frames.map(x=>x.seq),[1]);
      assert.deepEqual(progress.filter(x=>x.stage==='ready').map(x=>x.frame),[1],
        'a failed frame receipt must never announce a ready frame');
      assert.deepEqual(f.events,['suspend','set','set','rollback']);
      assert.deepEqual(f.native(),before);
      return;
    }
    if(held)assert.deepEqual(decoded,[1,1,2,3,4],'only skip exact duplicate controls');
    assert.deepEqual([pathReads,entryReads],held?[11,0]:route==='folder'?[0,5]:route==='fallback'?[2,4]:[5,0]);
    assert.equal(result.phase,'completed',result.error);
    assert.ok(result.result.rollback_verified && result.result.cancelled);
    assert.deepEqual(f.native(),before);
    assert.deepEqual(frames.map(x=>x.seq),[1,2,3,4]);
    assert.ok(frames.every(x=>x.redraw_completed && x.session===session && x.id===id));
    for(const frame of frames){
      assert.ok(!('redrawLayer' in frame));
      assert.deepEqual(Object.keys(frame.frame_timing).sort(),[
        'after_ms','batch_ms','before_ms','control_last_ms','control_ms','control_reads','native_ms','paint_ms',
        'prepare_ms','read_at_ms','ready_ms','redraw_progress_ms','target_ms','validate_ms','validate_progress_ms','verify_ms']);
      const t=frame.frame_timing;
      assert.equal(t.before_ms+t.prepare_ms+t.batch_ms+t.after_ms+t.verify_ms,t.paint_ms);
      assert.equal(t.control_reads,held && frame.seq===2?7:1);
      assert.ok(t.control_last_ms<=t.control_ms && t.target_ms<=t.after_ms);
      assert.ok(t.validate_progress_ms<=t.validate_ms && t.native_ms+t.redraw_progress_ms<=frame.redraw_ms);
      assert.ok(Object.values(frame.frame_timing).every(t=>Number.isFinite(t) && t>=0));
    }
    assert.deepEqual(progress.filter(x=>x.stage==='ready').map(x=>x.frame),[1,2,3,4]);
    const intermediate=progress.filter(x=>x.frame>1 && ['verify','write','redraw'].includes(x.stage));
    assert.deepEqual(intermediate.map(x=>[x.frame,x.stage]),[[3,'verify']]);
    return;
  }
  const id='1'.repeat(32),request={id,operation:'set_label',command:'gradient.effect',target,
    effect_gradient:{revision,gradient:{...gradient,stops:gradient.stops.map((stop,i)=>
      i===0?{...stop,rgb:[47,stop.rgb[1],stop.rgb[2]]}:stop)}}};
  const result=await submit(request),durable=JSON.parse(files.get('result-'+id+'.json'));
  assert.equal(result.phase,'failed');
  assert.equal(result.result_unknown,rollbackLost);
  assert.deepEqual(result.execution_exit,{schema:1,engine:'uxp-modal',exited:true});
  assert.match(result.error,/叠加渐变或保留样式读回不符/);
  assert.deepEqual(phases,['accepted','failed']);
  assert.deepEqual(result,durable);
  assert.equal(result.token,undefined);
  const diagnosis=result.effect_write_diagnostic;
  assert.equal(diagnosis?.paint_matches,true);
  assert.equal(diagnosis.layer_fields_match,true);
  assert.equal(diagnosis.protected_effect_matches,false);
  assert.deepEqual(diagnosis.protected_effect.layer_effects,[
    {field:'dropShadow',change:'changed'},{field:'innerShadowMulti',change:'changed'}]);
  assert.deepEqual(diagnosis.protected_effect.shadow_details,{
    dropShadow:{fields:[
      {field:'color',change:'changed',fields:[
        {field:'red',change:'changed',before_kind:'fractional',after_kind:'fractional',absolute_delta:'at_most_1e-6'}]},
      {field:'opacity',change:'changed',fields:[
        {field:'_unit',change:'changed',before_kind:'string',after_kind:'string',
          before_token:'percentUnit',after_token:'other'}]},
      {field:'other',change:'changed'}
    ]},
    innerShadowMulti:{count_changed:true,truncated:true,items:[{index:1,change:'changed',fields:[
      {field:'distance',change:'changed',fields:[
        {field:'_value',change:'changed',before_kind:'integer',after_kind:'fractional',absolute_delta:'at_most_1'}]},
      {field:'transferSpec',change:'changed',fields:[
        {field:'name',change:'changed',before_kind:'string',after_kind:'string'}]}
    ]}]}
  });
  assert.doesNotMatch(JSON.stringify(diagnosis),/private-|privateContourData|17\.125|14\.5/);
  assert.deepEqual(f.events,['suspend','set','rollback']);
  assert.deepEqual(f.propertyReads,[]);
  if(!rollbackLost)assert.deepEqual(f.native(),before);
  assert.deepEqual(await submit(request),durable);
  assert.deepEqual(f.events,['suspend','set','rollback']);
}

// A stack of genuine independent sources exercises the readback fast path
// differently from duplicating the same source in a new stack.
async function verifyContinuousDrag(count,compat=false) {
  const f=fixture(),fx=f.native().layerEffects;
  if(count>1){
    fx.gradientFillMulti=Array.from({length:count},(_,i)=>{
      const item=clone(fx.gradientFill);
      item.angle._value=i+12;
      item.gradient.name='original '+i;
      if(i===count-1)item.enabled=false;
      return item;
    });
    delete fx.gradientFill;
  }
  const initial=clone(f.native());
  f.flags.compat=compat;
  f.ps.core.redrawDocument=async()=>{};
  const obs=await f.labels.observeEffectGradient(f.target,true);
  assert.equal(obs.stack.length,count);
  const paint={revision:obs.revision,fill:obs.gradient,stroke:{kind:'solid',enabled:false,width:0,rgb:[0,0,0]}};
  const key={id:'continuous',session:'test',token:'tok'};
  let sent=0,seen=0;
  const outcome=await f.labels.setLabel({...key,command:'shape.preview',target:f.target,
    expires_at_ms:Date.now()+5000,paint,effect_index:0,effect_stack_v1:true},{
    read:async()=>{
      const seq=++sent,gradient=clone(obs.gradient),stack=clone(obs.stack);
      gradient.options.angle=Number((-40+seq*3.71).toFixed(2));
      stack[0]={...stack[0],gradient,opacity:92,mode:'linearBurn'};
      const packet={...key,seq,phase:seq===21?'cancel':'preview',lease_until_ms:Date.now()+4000,
        paint:{...paint,fill:gradient,effect_stack:stack}};
      assert.ok(JSON.stringify(packet).length<=16384);
      return packet;
    },
    applied:async receipt=>{
      assert.equal(receipt.seq,++seen);
      assert.equal(receipt.redraw_completed,true);
      const current=f.native().layerEffects;
      const list=current.gradientFillMulti || [current.gradientFill];
      assert.equal(list.length,count);
      assert.equal(list[0].angle._value,Number((-40+seen*3.71).toFixed(2)));
      assert.equal(list[0].mode._value,'linearBurn');
      assert.equal(list[0].opacity._value,92);
      if(count>1)assert.deepEqual(list.slice(1),initial.layerEffects.gradientFillMulti.slice(1));
      assert.deepEqual(current.dropShadow,initial.layerEffects.dropShadow);
    }
  });
  assert.equal(seen,20);
  assert.equal(f.flags.pairs || 0,compat?0:20);
  assert.equal(outcome.preview.effect_reads.rows,40);
  assert.equal(outcome.preview.effect_reads.paired,compat?0:20);
  assert.equal(f.flags.previewReads+(f.flags.pairs || 0),40);
  assert.equal(f.events.filter(e=>e==='set').length,20);
  assert.equal(f.events.filter(e=>e==='rollback').length,1);
  assert.ok(outcome.cancelled && outcome.rollback_verified);
  assert.deepEqual(f.native(),initial);
}

async function verifyInterruptedDrag(change,compat,interrupt="after-ack") {
  const f=fixture(),fx=f.native().layerEffects;
  fx.gradientFillMulti=Array.from({length:5},(_,i)=>{
    const item=clone(fx.gradientFill);
    item.gradient.name='source '+i;
    item.angle._value=10+i;
    return item;
  });
  delete fx.gradientFill;
  const initial=clone(f.native());
  f.flags.compat=compat;
  let redraws=0;
  f.ps.core.redrawDocument=async ({documentID})=>{
    assert.equal(documentID,f.target.document_id);
    redraws++;
    if(interrupt==='during-redraw' && redraws===10)loseTarget();
  };
  const obs=await f.labels.observeEffectGradient(f.target,true);
  const paint={revision:obs.revision,fill:obs.gradient,stroke:{kind:'solid',enabled:false,width:0,rgb:[0,0,0]}};
  const key={id:'interrupted',session:'test',token:'tok'};
  const stack=obs.stack.map(row=>({...row,gradient:clone(obs.overlays[row.source])}));
  let sent=0,seen=0;
  const loseTarget=()=>{
    if(change==='document')f.app.activeDocument={...f.doc,id:19};
    else if(change==='selection')f.doc.activeLayers=[f.sibling];
    else if(change==='history')f.doc.activeHistoryState.id++;
    else f.flags.cancelAfterWrite=true;
  };
  await assert.rejects(f.labels.setLabel({...key,command:'shape.preview',target:f.target,
    expires_at_ms:Date.now()+5000,paint,effect_index:0,effect_stack_v1:true},{
    stage:async name=>{
      if(name===interrupt && sent===10)loseTarget();
    },
    read:async()=>{
      // Keep dragging after losing the original target. There is no commit
      // packet to catch a stale target on behalf of the preview path.
      const seq=++sent;
      assert.ok(seq<=11);
      const item=stack[(seq-1)%stack.length];
      item.gradient.options.angle=20+seq;
      item.opacity=93-seq;
      item.mode=seq%2?'linearBurn':'multiply';
      return {...key,seq,phase:'preview',lease_until_ms:Date.now()+4000,
        paint:clone({...paint,fill:stack[0].gradient,effect_stack:stack})};
    },
    applied:async receipt=>{
      assert.equal(receipt.seq,++seen);
      assert.equal(receipt.redraw_completed,true);
      const current=f.native().layerEffects;
      assert.deepEqual(current.dropShadow,initial.layerEffects.dropShadow);
      assert.equal(current.gradientFillMulti.length,5);
      current.gradientFillMulti.forEach((entry,i)=>{
        assert.equal(entry.angle._value,stack[i].gradient.options.angle);
        assert.equal(entry.opacity._value,stack[i].opacity);
        assert.equal(entry.mode._value,stack[i].mode);
      });
      if(seen===10 && interrupt==='after-ack')loseTarget();
    }
  }),error=>{
    assert.match(error.message,change==='cancel'?/cancelled preview/:change==='history'?/历史已改变/:/Preview target changed/);
    // A rollback on another active document cannot be certified by this host.
    assert.equal(!!error.resultUnknown,change!=='cancel');
    return true;
  });
  assert.equal(sent,interrupt==='after-ack'?11:10);
  assert.equal(seen,interrupt==='after-ack'?10:9);
  assert.equal(redraws,interrupt==='redraw-native'?10:11); // includes one restoration
  assert.deepEqual(f.events,['suspend',...Array(10).fill('set'),'rollback']);
  assert.deepEqual(f.native(),initial);
}

// Fit-to-screen and a layer read can both yield to another tab before the
// queued layer-effects + zoom batch. Count actual dispatches, not just rollbacks.
async function verifyPendingFrame(change,legacy=true,compat=false){
  const f=fixture(),fx=f.native().layerEffects;
  f.flags.compat=compat;
  fx.gradientFillMulti=Array.from({length:5},(_,i)=>{
    const item=clone(fx.gradientFill);
    item.angle._value=10+i;return item;
  });
  delete fx.gradientFill;
  const initial=clone(f.native()),base=f.ps.action.batchPlay.bind(f.ps.action);
  let fits=0,zooms=0,redraws=0,sent=0,ack=0,interrupted=false;
  f.doc.width=600;f.doc.height=450;
  if(!legacy)f.ps.core.redrawDocument=async()=>{redraws++;};
  const interrupt=()=>{
    interrupted=true;
    if(change==='document')f.app.activeDocument={...f.doc,id:25};
    else if(change==='selection')f.doc.activeLayers=[f.sibling];
    else if(change==='none')f.doc.activeLayers=[];
    else if(change==='lock')f.anchor.allLocked=true;
    else if(change==='ancestor')f.parent.allLocked=true;
    else if(change==='history')f.doc.activeHistoryState.id++;
    else if(change==='order')f.parent.layers.reverse();
    else if(change==='profile')f.doc.colorProfileName='Another profile';
    else f.flags.cancelNow=true;
  };
  f.ps.action.batchPlay=async (commands,options={})=>{
    if(commands[0]._target?.[0]?._value==='fitLayersOnScreen'){
      fits++;
      if(change!=='valid')interrupt();
      return [{},{zoom:unit('percentUnit',1)}];
    }
    if(commands.some(c=>c._target?.[0]?._property==='viewTransform')){
      const out=[];
      for(const c of commands){
        const key=c._target[0]._property;
        if(key==='zoom' && c._obj==='set'){zooms++;out.push({});}
        else if(key==='zoom')out.push({zoom:unit('percentUnit',1)});
        else if(key==='viewTransform')out.push({viewTransform:[1,0,0,1,0,0]});
        else out.push(...await base([c],options));
      }
      return out;
    }
    const result=await base(commands,options);
    if(!legacy && change!=='valid' && change!=='redraw-cancel' &&
       sent===1 && !interrupted && commands[0]._obj==='multiGet')interrupt();
    return result;
  };
  const labels=createLabels(f.ps,'test',{legacyPreview:legacy,nativeGradientView:legacy});
  const obs=await labels.observeEffectGradient(f.target,true),key={id:'pending',session:'test',token:'tok'};
  const paint={revision:obs.revision,fill:obs.gradient,stroke:{kind:'solid',enabled:false,width:0,rgb:[0,0,0]}};
  const stack=obs.stack.map(row=>({...row,gradient:clone(obs.overlays[row.source])}));
  stack[3].gradient.options.angle=57;
  const run=labels.setLabel({...key,command:'shape.preview',target:f.target,paint,effect_index:0,
    effect_stack_v1:true,expires_at_ms:Date.now()+5000,gradient_view_v1:legacy,gradient_view_pulse_v1:legacy},{
    gradientView:legacy,gradientViewPulse:legacy,
    stage:async name=>{if(change==='redraw-cancel' && name==='redraw-native')interrupt();},
    read:async()=>({...key,seq:++sent,phase:sent===1?'preview':'cancel',lease_until_ms:Date.now()+4000,
      paint:{...paint,effect_stack:stack},...(legacy?{navigation:{serial:1,gesture:1,dx:0,dy:0,w:600,h:450,fit:true,dpi:1,end:true,zoom:false}}:{})}),
    applied:async()=>{ack++;}
  });
  const valid=change==='valid',afterWrite=change==='redraw-cancel';
  let error;
  try { assert.ok((await run).rollback_verified); } catch(e) { error=e; }
  assert.equal(interrupted,!valid,change);
  assert.equal(fits,Number(legacy),change);
  assert.equal(zooms,valid&&legacy?2:0,change+' stale zoom');
  assert.deepEqual(f.events,['suspend',...(valid||afterWrite?['set']:[]),'rollback'],change);
  assert.equal(ack,Number(valid),change+' stale ack');
  assert.equal(sent,valid?2:1);
  if(!legacy)assert.equal(redraws,valid?2:1,change+' preview vs rollback');
  assert.deepEqual(f.native(),initial);
  if(valid)assert.ifError(error);
  else{
    assert.match(error?.message,/Preview target changed|cancelled preview|请先解锁|叠加渐变历史已改变|叠加渐变目标(图层位置)?已改变/);
    assert.equal(!!error.resultUnknown,!change.includes('cancel'));
  }
}

// A stationary control must keep checking identity, cancellation and lease.
// A new frame or a terminal packet never inherits authorization from the hold.
async function verifyHeldFrame(fault){
  const f=fixture(),initial=clone(f.native());
  f.ps.core.redrawDocument=async()=>{};
  const obs=await f.read(),key={id:'held',session:'test',token:'tok'};
  const paint={revision:obs.revision,fill:clone(obs.gradient),stroke:{kind:'solid',enabled:false,width:0,rgb:[0,0,0]}};
  paint.fill.options.angle=42;
  const originalNow=Date.now,timer=global.setTimeout;
  const start=originalNow(),delays=[],acks=[],checks=[];
  let clock=start,reads=0,waiting=false;
  let packet={...key,phase:'preview',seq:1,lease_until_ms:start+4000,paint};
  const layers=f.doc.activeLayers;
  Object.defineProperty(f.doc,'activeLayers',{get(){
    if(waiting)checks.push(clock-start);
    return layers;
  }});
  const io={
    read:async()=>{
      if(++reads===1)return packet;
      waiting=true;
      if(fault==='expiry')clock=start+4001;
      if(fault==='switch' && clock-start>=40)layers[0]=f.sibling;
      if(fault==='cancel' && reads===3)f.flags.cancelNow=true;
      if(fault==='changed' && reads===3)return {...packet,token:'wrong'};
      if(fault==='edit' && reads===3){
        waiting=false;
        const next=clone(packet);
        next.seq=2;next.paint.fill.options.angle=72;
        return next;
      }
      if(fault==='renew' && clock>=packet.lease_until_ms-3500)
        packet={...packet,lease_until_ms:clock+4000};
      if(reads>340)throw Error('unexpected wait');
      if((fault==='edit' && reads===4) || clock-start>=(fault==='renew'?4200:500)){
        waiting=false;
        return {...packet,seq:fault==='edit'?3:2,phase:'cancel'};
      }
      return packet;
    },
    applied:async value=>acks.push(value.seq)
  };
  if(fault==='edit'){
    // Distinct delays separate mailbox reads, the repeat timer, progress
    // I/O, ancestry validation and Photoshop's redraw in a single frame.
    const {read,applied}=io,siblings=f.parent.layers;
    Object.defineProperty(f.parent,'layers',{get(){clock+=5;return siblings;}});
    io.read=async()=>{clock+=13;return read();};
    io.stage=async name=>{clock+=name==='validate-frame'?7:name==='redraw-native'?3:0;};
    f.ps.core.redrawDocument=async()=>{clock+=11;};
    io.applied=async value=>{
      const t=value.frame_timing;
      assert.equal(t.control_reads,value.seq===1?1:2);
      assert.equal(t.control_last_ms,13);
      assert.equal(t.control_ms,13*t.control_reads);
      assert.equal(t.validate_progress_ms,7);
      assert.equal(t.target_ms,5);
      assert.equal(t.redraw_progress_ms,3);
      assert.equal(t.native_ms,11);
      await applied(value);
    };
  }
  const run=()=>f.labels.setLabel({...key,command:'shape.preview',target:f.target,
    expires_at_ms:start+5000,paint,effect_index:0},io);
  try{
    Date.now=()=>clock;
    global.setTimeout=(cb,ms)=>{delays.push(ms);clock+=ms;cb();};
    if(['switch','cancel','changed'].includes(fault)){
      const expected={switch:/target changed/,cancel:/cancelled preview/,changed:/Invalid preview identity/};
      await assert.rejects(run(),expected[fault]);
    }else{
      const outcome=await run();
      assert.ok(outcome.verified && outcome.rollback_verified);
      assert.equal(outcome.preview.reason,fault==='expiry'?'lease-expired':'cancel');
    }
  }finally{Date.now=originalNow;global.setTimeout=timer;}
  assert.deepEqual(acks,fault==='edit'?[1,2]:[1]);
  assert.deepEqual(f.events,['suspend','set',...(fault==='edit'?['set']:[]),'rollback']);
  assert.deepEqual(f.native(),initial);
  if(fault==='hold'){
    assert.equal(checks[0],0);
    assert.ok(checks.length>=4 && checks.length<=8,'bounded target checks: '+checks);
    assert.ok(delays.includes(4) && delays.every(ms=>ms>0 && ms<=16),'active and resume delays');
  }
  if(fault==='renew'){
    assert.ok(checks.length>=40 && checks.length<75,'bounded target checks across renewals: '+checks.length);
    assert.ok(delays.slice(0,-6).every(ms=>ms<=16) && delays.at(-1)===40,'resume budget survives lease renewal');
  }
  if(fault==='switch'){
    // A separate verification may still wait for the restored history.
    assert.ok(checks[1]>=40 && checks[1]<=120,'detect the idle switch at the next target check');
    assert.equal(reads,checks[1]/4+2,'no more mailbox reads after the target changed');
  }
}

async function verifyIndependentStackFrames(compat,scenario) {
  const f=fixture(),fx=f.native().layerEffects;
  fx.gradientFillMulti=Array.from({length:5},(_,i)=>{
    const item=clone(fx.gradientFill);
    item.gradient.name='Untouched '+i;
    item.gradient.colors=Array.from({length:25},(_,j)=>stop(Math.round(j*4096/24),j+i));
    return item;
  });
  delete fx.gradientFill;
  f.flags.compat=compat;
  f.ps.core.redrawDocument=async()=>{};
  const initial=clone(f.native());
  const obs=await f.labels.observeEffectGradient(f.target,true,true,true);
  const stack=clone(obs.stack);
  // The last row is not edited. A native API may retain or normalize its
  // command object. No reference to that object may reach another frame.
  for(let i=0;i<4;i++)stack[i].gradient=clone(obs.overlays[i]);
  const paint={revision:obs.revision,fill:obs.gradient,stroke:{kind:'solid',enabled:false,width:0,rgb:[0,0,0]}};
  const key={id:'multi-preview',session:'test',token:'tok'};
  let sent=0,seen=0;
  f.flags.afterSet=(command,result)=>{
    command.gradientFillMulti.at(-1).gradient.name='Mutated by host';
    command.gradientFillMulti[0].gradient.colors[9].color.red=240;
    if(seen===2 && scenario==='readback')result.gradientFillMulti[1].gradient.colors[9].color.red=242;
  };
  const preview=f.labels.setLabel({...key,command:'shape.preview',target:f.target,
    expires_at_ms:Date.now()+5000,paint,effect_index:0,effect_stack_v1:true},{
    read:async()=>{
      const seq=++sent;
      if(seq===2){
        stack[3].gradient.options.angle=-0.48;
        stack[3].opacity=92;
        stack[1].mode='linearBurn';
      }
      if(seq===3){
        if(scenario==='invalid')stack[2].gradient.stops[12].rgb[1]=256;
        // A fresh get may change the insertion order of the host fields.
        const fx=f.native().layerEffects;
        fx.gradientFillMulti[3]=Object.fromEntries(Object.entries(fx.gradientFillMulti[3]).reverse());
        if(scenario==='external')f.native().layerEffects.gradientFillMulti[3].gradient.colors[24].color.red++;
        stack[2].gradient.stops[8].rgb[2]=215;
        stack[0].name='改名';
      }
      if(seq===4)[stack[0],stack[3]]=[stack[3],stack[0]];
      if(seq===5)stack[0].gradient.options.angle=0.25;
      if(seq===1)stack[0].gradient.options.angle=42;
      return {...key,seq,phase:seq===6?'cancel':'preview',lease_until_ms:Date.now()+4000,
        paint:{...paint,fill:stack[0].gradient,effect_stack:stack}};
    },
    applied:async receipt=>{
      assert.equal(receipt.seq,++seen);
      const actual=f.native().layerEffects.gradientFillMulti;
      assert.deepEqual(actual[4],initial.layerEffects.gradientFillMulti[4]);
      for(let i=0;i<4;i++){
        const row=stack[i];
        assert.equal(actual[i].gradient.name,row.name??('Untouched '+row.source));
        assert.equal(actual[i].angle._value,row.gradient.options.angle);
        assert.equal(actual[i].opacity._value,row.opacity);
        assert.equal(actual[i].mode._value,row.mode);
        assert.equal(actual[i].gradient.colors[9].color.red,9+row.source);
        assert.equal(actual[i].gradient.colors[8].color.blue,row.gradient.stops[8].rgb[2]);
      }
    }
  });
  if(scenario==='ok'){
    const result=await preview;
    assert.ok(result.cancelled && result.rollback_verified);
    assert.equal(seen,5);
  }else{
    await assert.rejects(preview,scenario==='external'?/预览期间叠加渐变已改变/:
      scenario==='readback'?/读回不符/:/Invalid gradient stops/);
    assert.equal(seen,2);
  }
  assert.deepEqual(f.events,['suspend',...Array(seen+(scenario==='readback'?1:0)).fill('set'),'rollback']);
  assert.deepEqual(f.native(),initial);
}

async function verifyParameterOnlyEdits() {
  const f=fixture(),fx=f.native().layerEffects,source=fx.gradientFill;
  source.offset.privateOffset={value:17};
  source.gs99=enumeration('gradientInterpolationMethodType','linear');
  source.gradient.colors=Array.from({length:32},(_,i)=>({
    ...stop(Math.round(4096*i/31),i+0.25),midpoint:25+i,privateStop:[i,7]
  }));
  source.gradient.colors[31].color={_obj:'RGBColor',redFloat:1.07,greenFloat:-0.02,blueFloat:0.234};
  source.gradient.transparency[0].extra={id:42};
  const initial=clone(source);
  const obs=await f.labels.observeEffectGradient(f.target,true,true,true);
  const stack=['linear','radial','angle','reflected','diamond'].map((style,i)=>{
    const gradient=clone(obs.gradient);
    if(i)Object.assign(gradient.options,{style,angle:i/10,offset_y:-i,smoothness:i*512});
    if(i===3)gradient.method='perceptual';
    if(i===4)gradient.opacity_stops[0].opacity=25;
    return {...obs.stack[0],gradient};
  });
  await f.write(obs,obs.gradient,{effect_gradient:{revision:obs.revision,gradient:obs.gradient,stack}});
  const rows=f.native().layerEffects.gradientFillMulti;
  assert.deepEqual(rows[0],initial);
  for(const [i,item] of rows.entries()){
    const expected=clone(initial);
    if(i){
      expected.type._value=stack[i].gradient.options.style;
      expected.angle._value=i/10;
      expected.offset.vertical=unit('percentUnit',-i);
      expected.gradient.interfaceIconFrameDimmed=i*512;
    }
    if(i===3)expected.gs99._value='perceptual';
    if(i===4)expected.gradient.transparency[0].opacity._value=25;
    assert.deepEqual(item,expected);
  }
}

async function verifyOverlayBatch(fault) {
  const f=fixture(),initial=clone(f.native()),key={id:'paired',session:'test',token:'tok'};
  f.ps.core.redrawDocument=async()=>{};
  f.flags.compat=fault==='compat';
  const obs=await f.labels.observeEffectGradient(f.target,true);
  const paint={revision:obs.revision,fill:clone(obs.gradient),stroke:{kind:'solid',enabled:false,width:0,rgb:[0,0,0]}};
  f.flags.pairFault=fault;
  f.flags.afterSet=()=>{
    if(fault==='history')f.doc.activeHistoryState.id++;
    if(fault==='locked')f.parent.allLocked=true;
    if(fault==='cancelled')f.flags.cancelNow=true;
  };
  let seq=0,acks=0,orderReads=0;
  const siblings=f.parent.layers;
  Object.defineProperty(f.parent,'layers',{get(){
    if(seq>0 && seq<=2 && !f.events.includes('rollback'))orderReads++;
    return siblings;
  }});
  const run=()=>f.labels.setLabel({...key,command:'shape.preview',target:f.target,paint,
    expires_at_ms:Date.now()+5000,effect_index:0,effect_stack_v1:true},{
      read:async()=>{
        const fill=clone(paint.fill);
        fill.options.angle=30+(++seq);
        return {...key,seq,phase:seq<=2?'preview':'cancel',lease_until_ms:Date.now()+4000,
          paint:{...paint,fill,effect_stack:[{...obs.stack[0],gradient:fill}]}};
      },
      applied:async()=>{acks++;}
    });
  const ok=['normal','compat','fallback'].includes(fault);
  if(ok){
    const result=await run();
    assert.ok(result.rollback_verified);
    const reads=result.preview.effect_reads;
    assert.equal(reads.rows,4);
    assert.equal(reads.paired,fault==='normal'?2:0,'only successful paired reads');
    // Full sibling order before and after each setter. Standalone post-reads
    // need one more check after yielding to the host.
    assert.equal(orderReads,6-reads.paired,fault);
    assert.ok(reads.snapshot_chars>0);
  }else await assert.rejects(run(),({history:/历史已改变/,locked:/请先解锁/,cancelled:/取消|cancelled|读回不符/,
    wrong:/target changed/,missing:/未确认/,lost:/lost batch/,unrelated:/保留样式/,
    rejected:/rejected set/,invalid:/readback unavailable/})[fault],fault);
  assert.equal(acks,ok?2:0,fault);
  assert.deepEqual(f.events,['suspend','set',...(ok?['set']:[]),'rollback'],fault);
  assert.deepEqual(f.native(),initial,fault);
  const pairs=fault==='compat'?0:fault==='normal'?2:1;
  assert.equal(f.flags.pairs || 0,pairs,fault);
  if(ok){
    assert.equal(f.flags.previewReads,4-pairs+(fault==='fallback'?1:0),fault);
    assert.equal(f.flags.redrawReads || 0,fault==='normal'?0:2,fault);
  }
}

// Photoshop can return an equivalent angle in a different range. The
// setter is not idempotent: repeating the last verified intent is a read,
// even on commit. A fresh target check and sibling readback still matter.
async function verifyNormalizedStack(compat,scenario){
  const f=fixture(),initial=clone(f.native());
  f.flags.compat=compat;
  f.ps.core.redrawDocument=async()=>{};
  const obs=await f.labels.observeEffectGradient(f.target,true,true,true);
  const paint={revision:obs.revision,fill:obs.gradient,stroke:{kind:'solid',enabled:false,width:0,rgb:[0,0,0]}};
  const key={id:'normalized',session:'test',token:'tok'};
  const first=clone(obs.gradient),second=clone(obs.gradient);
  first.options.angle=-20;
  second.options.angle=-30;
  const rows=[{...obs.stack[0],gradient:first},{...obs.stack[0],gradient:second}];
  let sent=0;
  const acks=[];
  f.flags.afterSet=(command,actual)=>{
    for(const item of actual.gradientFillMulti)if(item.angle._value<0)item.angle._value+=360;
    if(sent===3 && scenario==='corrupt')actual.gradientFillMulti[1].gradient.colors[0].color.red=123;
    command.gradientFillMulti[1].angle._value=99;
  };
  const run=f.labels.setLabel({...key,command:'shape.preview',target:f.target,paint,
      expires_at_ms:Date.now()+5000,effect_index:0,effect_stack_v1:true},{
    read:async()=>{
      const seq=++sent;
      if(seq===2 && scenario==='external')f.native().layerEffects.gradientFillMulti[1].angle._value=331;
      if(seq===3)first.options.angle=-21;
      if(seq===4)rows[1].opacity=44;
      if(seq===5)rows[1].enabled=false;
      if(seq===6)rows[1].mode='linearBurn';
      if(seq===7){rows[1].name='Renamed';first.options.angle=-22;}
      if(seq===8)delete rows[1].gradient;
      return {...key,seq,phase:seq===9?scenario:'preview',lease_until_ms:Date.now()+4000,
        paint:clone({...paint,fill:first,effect_stack:rows})};
    },
    applied:async r=>{
      acks.push(r.redraw_completed);
      const [a,b]=f.native().layerEffects.gradientFillMulti;
      assert.equal(a.angle._value,first.options.angle+360);
      assert.equal(b.angle._value,sent===8?15:330);
      assert.equal(b.mode._value,rows[1].mode);
      assert.equal(b.opacity._value,rows[1].opacity);
      assert.equal(b.enabled,rows[1].enabled);
      assert.equal(b.gradient.name,rows[1].name ?? initial.layerEffects.gradientFill.gradient.name);
    }
  });
  const failure=['external','corrupt'].includes(scenario);
  if(failure){
    await assert.rejects(run,scenario==='external'?/预览期间叠加渐变已改变/:/读回不符/);
    assert.deepEqual(acks,scenario==='external'?[true]:[true,false]);
  }else{
    const result=await run;
    assert.equal(result.verified,true);
    assert.deepEqual(acks,[true,false,true,true,true,true,true,true]);
    assert.equal(result.preview.effect_reads.rows,scenario==='commit'?16:15);
    if(scenario==='cancel')assert.ok(result.cancelled && result.rollback_verified);
  }
  const writes=failure?(scenario==='external'?1:2):7;
  assert.deepEqual(f.events,['suspend',...Array(writes).fill('set'),scenario==='commit'?'commit':'rollback']);
  if(scenario!=='commit')assert.deepEqual(f.native(),initial);
  else assert.equal(f.native().layerEffects.gradientFillMulti[1].gradient.name,'Renamed');
}

async function main() {
  for(const route of ['slow-pulse','failed-pulse'])await verifyDurableReceipt(false,true,route);
  for(const compat of [false,true])for(const scenario of ['commit','cancel','external','corrupt'])
    await verifyNormalizedStack(compat,scenario);
  for(const compat of [false,true])for(const stage of ['publish-frame','redraw-native','during-redraw'])
    await verifyInterruptedDrag('history',compat,stage);
  for(const fault of ['history','normal','compat','fallback','wrong','missing','rejected','invalid','lost','unrelated','cancelled','locked'])
    await verifyOverlayBatch(fault);
  for(const fault of ['renew','hold','switch','changed','expiry','cancel','edit'])await verifyHeldFrame(fault);
  for(const compat of [false,true]){
    for(const fault of ['valid','document','selection','none','lock','ancestor','history','fit-cancel'])
      await verifyPendingFrame(fault,true,compat);
    for(const fault of ['valid','read-cancel','redraw-cancel','document','selection','none','lock','ancestor','history','order','profile'])
      await verifyPendingFrame(fault,false,compat);
  }
  await verifyParameterOnlyEdits();
  for(const compat of [false,true])for(const scenario of ['ok','invalid','readback','external'])
    await verifyIndependentStackFrames(compat,scenario);
  for(const compat of [false,true])for(const change of ['document','selection'])
    for(const stage of ['after-ack','redraw-native','publish-frame'])
      await verifyInterruptedDrag(change,compat,stage);
  await verifyInterruptedDrag('cancel',false,'publish-frame');
  for(const count of [1,5,12,32])await verifyContinuousDrag(count);
  await verifyContinuousDrag(5,true);
  {
    const f=fixture();
    const observe=names=>f.labels.observeEffectGradient(f.target,true,true,names);
    const apply=(o,stack)=>f.write(o,o.gradient,{effect_gradient:{revision:o.revision,gradient:o.gradient,stack}});
    const old=await observe(false);
    await assert.rejects(apply(old,[{...old.stack[0],name:'Light'}]),/名称/);
    const state=await observe(true),base=state.stack[0];
    for(const name of ['',false,'Hi\nThere','渐'.repeat(65)])
      await assert.rejects(apply(state,[{...base,name}]),/名称/);
    assert.deepEqual(f.events,[]);
    await apply(state,[{...base,name:'轻影'}]);
    assert.deepEqual(f.flags.renameBatch,[86,87]);
    assert.deepEqual(f.events,['suspend','set','set','commit']);
    const renamed=await observe(true);
    assert.deepEqual(renamed.overlay_names,['轻影']);
    await apply(renamed,[{...base,name:'阴影',enabled:false},{...base,name:'高光'}]);
    const edited=await observe(true);
    assert.deepEqual(edited.overlay_names,['阴影','高光']);
    await apply(edited,[edited.stack[1],edited.stack[0]]);
    const moved=await observe(true);
    assert.deepEqual(moved.overlay_names,['高光','阴影']);
    assert.equal(moved.stack[1].enabled,false);
  }
  for(const [mode,native] of [['subtract','blendSubtraction'],['divide','blendDivide']]){
    const f=fixture(),state=await f.labels.observeEffectGradient(f.target,true,true);
    const stack=[{...state.stack[0],mode}];
    await f.write(state,state.gradient,{effect_gradient:{revision:state.revision,gradient:state.gradient,stack}});
    assert.equal(f.native().layerEffects.gradientFill.mode._value,native);
    const saved=await f.labels.observeEffectGradient(f.target,true,true);
    assert.deepEqual(saved.stack,stack);
  }
  for(const plain of [false,true])for(const fail of [false,true]){
    const f=fixture(),row=f.native(),fx=row.layerEffects,context={document_id:7,kind:'shape-fill',layer_ids:[9]};
    if(plain){
      row.hasVectorMask=false;row.layerKind=9;delete row.AGMStrokeStyleInfo;
    }else row.AGMStrokeStyleInfo={strokeEnabled:true,strokeStyleContent:row.adjustment[0]};
    row.adjustment=[{...clone(fx.gradientFill),_obj:'gradientLayer'}];
    row.adjustment[0].offset.vertical=unit('percentUnit',0);
    row.adjustment[0].angle=unit('angleUnit',270);
    const shape=await f.labels.observeShape(context,true,{patterns:[]},null,true);
    assert.equal(shape.fill.options.angle,270);
    assert.equal(await f.labels.gradientInvitation(context,shape),'split');
    delete fx.gradientFill;
    assert.equal(await f.labels.gradientInvitation(context,shape),'convert');
    const before=clone(row);
    await assert.rejects(f.labels.observeEffectGradient(f.target,true,true,true,'stale'),/改变/);
    const state=await f.labels.observeEffectGradient(f.target,true,true,true,shape.revision);
    assert.equal(state.convert_fill_revision,shape.revision);
    assert.equal(state.gradient.options.angle,-90);
    assert.equal(state.gradient.stops[0].rgb[0],30);
    assert.deepEqual(f.native(),before);
    f.flags.privateChanged=fail && !plain;f.flags.maskLeft=fail && plain;
    const write=f.write(state,state.gradient,{effect_gradient:{revision:state.revision,gradient:state.gradient,stack:[...state.stack,...state.stack]}});
    if(fail){
      await assert.rejects(write,/读回/);
      assert.deepEqual(f.native(),before);
      assert.equal(f.events.at(-1),'rollback');
    }else{
      assert.equal((await write).count,1);
      assert.deepEqual(f.events,['suspend','solid','set','commit']);
      assert.equal(row.adjustment[0]._obj,'solidColorLayer');
      assert.equal(row.layerEffects.gradientFillMulti.length,2);
      assert.deepEqual(row.layerEffects.gradientFillMulti.map(item=>item.angle._value),[-90,-90]);
      assert.deepEqual(row.AGMStrokeStyleInfo,before.AGMStrokeStyleInfo);
      assert.deepEqual(row.layerEffects.dropShadow,before.layerEffects.dropShadow);
      assert.equal(await f.labels.gradientInvitation(context,{...shape,fill:{kind:'solid'}}),'style');
    }
  }
  for(const scenario of ['bare','shadow','placeholder','hidden','missing','legacy','tampered','inactive','wrongColor']){
    const f=fixture(),layer=f.native(),fx=layer.layerEffects;
    const observe=()=>f.labels.observeEffectGradient(f.target,true,scenario!=='legacy');
    const apply=(state,stack)=>f.write(state,state.gradient,{effect_gradient:{
      revision:state.revision,gradient:state.gradient,stack}});
    if(scenario==='legacy'){
      await assert.rejects(apply(await observe(),[]),/未确认/);
      assert.deepEqual(f.events,[]);
      continue;
    }
    if(scenario==='missing')f.flags.missingEffects=true;
    else if(scenario==='inactive')fx.gradientFill.enabled=false;
    else delete fx.gradientFill;
    if(scenario==='wrongColor')f.doc.mode='CMYKColor';
    if(scenario==='bare'||scenario==='placeholder'){
      f.flags.newStyle=true;
      layer.layerFXVisible=false;
      if(scenario==='bare')delete layer.layerEffects;
      else layer.layerEffects={scale:unit('percentUnit',100),gradientFillMulti:[{enabled:false,present:false}]};
    }
    if(scenario==='hidden'||scenario==='missing')layer.layerFXVisible=false;
    const state=await observe();
    if(['hidden','missing','wrongColor'].includes(scenario)){assert.equal(state.available,false);continue;}
    if(scenario==='inactive'){assert.equal(state.stack[0].enabled,false);assert.ok(!state.creating);continue;}
    assert.equal(state.creating,true);
    assert.deepEqual(f.events,[]);
    await assert.rejects(apply(state,[]),/未确认/);
    if(scenario==='tampered'){
      f.flags.privateChanged=true;
      await assert.rejects(apply(state,state.stack),/读回/);
      assert.equal(f.events.at(-1),'rollback');
      continue;
    }
    assert.equal((await apply(state,state.stack)).count,1);
    const created=await observe();
    assert.equal(created.can_clear,true);
    assert.equal(created.gradient.options.angle,90);
    assert.equal((await apply(created,[])).count,1);
    assert.equal(f.native().layerEffects.gradientFill,undefined);
    if(scenario==='shadow')assert.deepEqual(f.native().layerEffects,fx);
    assert.equal((await observe()).creating,true);
  }
  {
    const f=fixture(),fx=f.native().layerEffects;
    delete fx.dropShadow;
    delete fx.masterFXSwitch;
    f.flags.deriveVisibility=true;
    for(const enabled of [false,true]){
      const state=await f.labels.observeEffectGradient(f.target,true);
      assert.equal(state.stack[0].enabled,!enabled);
      await f.write(state,state.gradient,{effect_gradient:{revision:state.revision,
        gradient:state.gradient,stack:[{...state.stack[0],enabled}]}});
      assert.equal(f.native().layerFXVisible,enabled);
    }
    f.native().layerFXVisible=false;
    assert.equal((await f.labels.observeEffectGradient(f.target,true)).available,false);
  }
  {
    const f=fixture(),fx=f.native().layerEffects.gradientFill;
    fx.$gs99=enumeration('gradientInterpolationMethodType','linear');
    const obs=await f.labels.observeEffectGradient(f.target,true);
    assert.equal(obs.gradient.method,'linear');
    const stack=['classic','perceptual','linear'].map(method=>({...obs.stack[0],gradient:{...clone(obs.gradient),method}}));
    await f.write(obs,obs.gradient,{effect_gradient:{revision:obs.revision,gradient:obs.gradient,stack}});
    const expected=['classic','perceptual','linear'];
    assert.deepEqual(f.native().layerEffects.gradientFillMulti.map(e=>e.$gs99._value),expected);
    const pair=await f.labels.observeEffectGradient(f.target,true);
    assert.deepEqual(pair.overlays.map(e=>e.method),expected);
  }
  {
    const f=fixture();
    f.native().layerEffects.innerShadowMulti=[{_obj:'innerShadow',enabled:false,present:false,
      transferSpec:{_obj:'shapeCurveType',name:'线性'}}];
    const obs=await f.labels.observeEffectGradient(f.target,true);
    await f.write(obs,obs.gradient,{effect_gradient:{revision:obs.revision,gradient:obs.gradient,
      stack:[{...obs.stack[0],mode:'darkerColor',opacity:62},obs.stack[0]]}});
    assert.equal(f.native().layerEffects.gradientFillMulti.length,2);
    assert.equal(f.native().layerEffects.innerShadowMulti,undefined);
  }
  for(const [key,field] of [['bevelEmboss','transferSpec'],['bevelEmboss','mappingShape'],['innerGlow','transferSpec'],
    ['outerGlow','transferSpec'],['chromeFX','mappingShape']])for(const mode of ['localized','curve','custom','private','changed','disabled']){
    const f=fixture(),effect=f.native().layerEffects[key]={_obj:key,enabled:true,
      useShape:true,softness:unit('pixelsUnit',2),[field]:{_obj:'shapeCurveType',name:'线性'}};
    if(mode==='custom')effect[field].name='Custom';
    if(mode==='curve')effect[field].curve=[{_obj:'curvePoint',horizontal:0,vertical:0},{_obj:'curvePoint',horizontal:255,vertical:254}];
    if(mode==='private')effect[field].extra=true;
    const before=clone(f.native()),obs=await f.labels.observeEffectGradient(f.target,true);
    f.flags.afterSet=(sent,read)=>{
      assert.deepEqual(sent[key],before.layerEffects[key]);
      read[key][field]={_obj:'shapeCurveType',name:'$$$/Contours/Defaults/Linear=Linear'};
      if(mode==='changed')read[key].softness._value+=.001;
      if(mode==='disabled')read[key].enabled=false;
    };
    const apply=()=>f.write(obs,obs.gradient,{effect_gradient:{revision:obs.revision,gradient:obs.gradient,
      stack:[obs.stack[0],{...obs.stack[0],mode:'pinLight'}]}});
    if(mode==='localized'){
      await apply();
      assert.equal(f.native().layerEffects.gradientFillMulti.length,2);
    }else{
      await assert.rejects(apply,new RegExp('保留样式读回不符（'+key+'）'));
      assert.deepEqual(f.events,['suspend','set','rollback']);
      assert.deepEqual(f.native(),before);
    }
  }
  for(const mode of ['linear','resource','custom','extra','changed','curve']){
    const f=fixture(),shadow=f.native().layerEffects.dropShadow;
    shadow.transferSpec={_obj:'shapeCurveType',name:mode==='custom'?'Custom':'Default',
      curve:[{_obj:'curvePoint',horizontal:0,vertical:0},{_obj:'curvePoint',horizontal:255,vertical:255}]};
    if(mode==='curve')shadow.transferSpec.curve[1].vertical=254;
    if(mode==='extra')shadow.transferSpec.extra=1;
    const before=clone(f.native()),obs=await f.labels.observeEffectGradient(f.target,true);
    f.flags.readShadow=read=>{
      read.transferSpec={_obj:'shapeCurveType',name:mode==='resource'?'$$$/Contours/Defaults/Linear=Linear':'Linear'};
      if(mode==='changed')read.enabled=!read.enabled;
    };
    const apply=()=>f.write(obs,obs.gradient,{effect_gradient:{revision:obs.revision,gradient:obs.gradient,
      stack:[obs.stack[0],{...obs.stack[0],mode:'pinLight'}]}});
    if(['linear','resource'].includes(mode)){
      await apply();
      assert.equal(f.native().layerEffects.gradientFillMulti.length,2);
    }else{
      await assert.rejects(apply,/保留样式读回不符/);
      assert.deepEqual(f.events,['suspend','set','rollback']);
      assert.deepEqual(f.native(),before);
    }
  }
  for(const [count,mutate,reason] of [
    [1,e=>e.angle._value=73.83,/图层样式 · 渐变叠加读回不符.*角度.*73.82 → 73.83/],
    [1,e=>e.gradient.colors[1].midpoint=94,/渐变叠加读回不符.*第2个颜色色标中点.*95 → 94/],
    [2,e=>e.gradient.colors[1].location--,/第2条渐变叠加读回不符.*第2个颜色色标位置/],
    [2,e=>e.gradient.transparency[1].midpoint=6,/第2条渐变叠加读回不符.*不透明度色标中点.*5 → 6/],
    [1,e=>e.gradient.colors[1].color.red=91,/渐变叠加读回不符.*第2个色标颜色/],
    [2,null,null]
  ]){
    const f=fixture(),obs=await f.labels.observeEffectGradient(f.target,true);
    const before=clone(f.native()),base=obs.stack[0],gradient=clone(obs.gradient);
    gradient.options.angle=73.82;
    gradient.stops[1].midpoint=95;
    gradient.opacity_stops[1].midpoint=5;
    const stack=[...(count===2?[base]:[]),{...base,gradient}];
    f.flags.afterSet=(_,fx)=>{
      const e=count===2?fx.gradientFillMulti[1]:fx.gradientFill;
      e.angle._value=73.8200073242188;
      if(mutate)mutate(e);
    };
    const write=f.write(obs,count===2?obs.gradient:gradient,{effect_gradient:{
      revision:obs.revision,gradient:count===2?obs.gradient:gradient,stack}});
    if(mutate){
      await assert.rejects(write,reason);
      assert.deepEqual(f.events,['suspend','set','rollback']);
      assert.deepEqual(f.native(),before);
    }else{
      await write;
      assert.equal(f.native().layerEffects.gradientFillMulti[1].gradient.colors[1].midpoint,95);
      assert.equal(f.events.at(-1),'commit');
    }
  }
  for(const opacity of [92,92.25]){
    const f=fixture(),obs=await f.labels.observeEffectGradient(f.target,true);
    const before=clone(f.native()),base=obs.stack[0],gradient=clone(obs.gradient);
    gradient.options.angle=-.48;
    const stack=[{...base,mode:'linearBurn',opacity},base,base,{...base,gradient},base];
    f.flags.roundOverlayOpacity=true;
    const write=f.write(obs,obs.gradient,{effect_gradient:{revision:obs.revision,gradient:obs.gradient,stack}});
    if(opacity===92){
      await write;
      const state=await f.labels.observeEffectGradient(f.target,true);
      assert.equal(state.stack.length,5);
      assert.equal(state.stack[0].mode,'linearBurn');
      assert.equal(state.stack[0].opacity,92);
      assert.equal(state.overlays[3].options.angle,-.48);
      assert.deepEqual(f.native().layerEffects.dropShadow,before.layerEffects.dropShadow);
    }else{
      await assert.rejects(write,/第1条渐变叠加不透明度读回不符/);
      assert.deepEqual(f.events,['suspend','set','rollback']);
      assert.deepEqual(f.native(),before);
    }
  }
  for(const mode of ['edit','corrupt','stale','invalid','legacy']){
    const f=fixture(),obs=await f.labels.observeEffectGradient(f.target,mode!=='legacy');
    const original={source:0,enabled:true,mode:'multiply',opacity:87};
    if(mode!=='legacy')assert.deepEqual(obs.stack,[original]);
    const gradient=clone(obs.gradient);
    gradient.options.angle=72;
    const copy={...original,enabled:false,mode:'screen',opacity:42,gradient};
    if(mode==='invalid')copy.source=1;
    if(mode==='stale')f.native().layerEffects.gradientFill.opacity._value=63;
    f.flags.siblingChanged=mode==='corrupt';
    const before=clone(f.native());
    const apply=(state,stack)=>f.write(state,state.gradient,{effect_gradient:{
      revision:state.revision,gradient:state.gradient,stack}});
    if(mode!=='edit'){
      await assert.rejects(()=>apply(obs,[copy,original]));
      assert.deepEqual(f.events,mode==='corrupt'?['suspend','set','rollback']:[]);
      assert.deepEqual(f.native(),before);
      continue;
    }
    await apply(obs,[copy,original]);
    const pair=await f.labels.observeEffectGradient(f.target,true);
    assert.equal(pair.overlays[0].options.angle,72);
    assert.deepEqual(pair.stack,[{source:0,enabled:false,mode:'screen',opacity:42},{...original,source:1}]);
    assert.deepEqual(f.native().layerEffects.gradientFillMulti[1],before.layerEffects.gradientFill);
    await apply(pair,[pair.stack[0]]);
    assert.ok(!f.native().layerEffects.gradientFillMulti);
    assert.deepEqual(f.native().layerEffects.dropShadow,before.layerEffects.dropShadow);
    const muted=await f.labels.observeEffectGradient(f.target,true);
    assert.equal(muted.stack[0].enabled,false);
    await apply(muted,[{...muted.stack[0],enabled:true}]);
    assert.equal(f.native().layerEffects.gradientFill.enabled,true);
  }
  for(const mode of ['move','edit','corrupt','disabled','duplicate','short','invalid']){
    const f=fixture(),fx=f.native().layerEffects;
    fx.gradientFillMulti=[clone(fx.gradientFill),clone(fx.gradientFill),clone(fx.gradientFill)];
    delete fx.gradientFill;
    fx.gradientFillMulti[1].opacity._value=57;
    fx.gradientFillMulti[2].mode._value='normal';
    if(mode==='disabled')fx.gradientFillMulti[2].enabled=false;
    const obs=await f.read();
    assert.equal(obs.reorder,mode!=='disabled');
    const order=({duplicate:[1,1,0],short:[1,0],invalid:[true,0,2]})[mode] || [2,0,1];
    const gradient=clone(obs.gradient),second=clone(obs.overlays[1]);
    const effect_gradient={revision:obs.revision,index:0,gradient,order};
    if(mode==='edit'){
      gradient.options.angle=38.01;
      second.options.angle=76.02;
      effect_gradient.changes=[{index:1,gradient:second}];
    }
    f.flags.siblingChanged=mode==='corrupt';
    const before=clone(f.native()),write=()=>f.write(obs,gradient,{effect_gradient});
    if(mode==='move'||mode==='edit'){
      await write();
      assert.deepEqual(f.events,['suspend','set','commit']);
      const expected=before.layerEffects.gradientFillMulti;
      expected[0].angle._value=gradient.options.angle;
      expected[1].angle._value=second.options.angle;
      before.layerEffects.gradientFillMulti=order.map(i=>expected[i]);
      assert.deepEqual(f.native(),before);
    }else{
      await assert.rejects(write);
      assert.deepEqual(f.events,mode==='corrupt'?['suspend','set','rollback']:[]);
      assert.deepEqual(f.native(),before);
    }
  }
  for(const mode of ['both','sibling','duplicate','disabled','changed','corrupt']){
    const f=fixture(),fx=f.native().layerEffects;
    fx.gradientFillMulti=[clone(fx.gradientFill),clone(fx.gradientFill),clone(fx.gradientFill)];
    delete fx.gradientFill;
    fx.gradientFillMulti[1].opacity={_unit:'percentUnit',_value:57};
    if(mode==='disabled')fx.gradientFillMulti[1].enabled=false;
    const obs=await f.read();assert.equal(obs.multi_edit,true);
    const gradient=clone(obs.overlays[0]),second=clone(obs.overlays[1]||gradient);
    if(mode!=='sibling')gradient.options.angle=31.01;
    second.options.angle=83.02;
    const changes=[{index:1,gradient:second}];
    if(mode==='duplicate')changes.push(changes[0]);
    if(mode==='changed')fx.gradientFillMulti[2].enabled=false;
    f.flags.siblingChanged=mode==='corrupt';
    const before=clone(f.native());
    const write=()=>f.write(obs,gradient,{effect_gradient:{revision:obs.revision,index:0,gradient,changes}});
    if(mode==='both'||mode==='sibling'){
      await write();
      assert.deepEqual(f.events,['suspend','set','commit']);
      const list=f.native().layerEffects.gradientFillMulti;
      assert.equal(list[0].angle._value,gradient.options.angle);
      assert.equal(list[1].angle._value,83.02);
      assert.equal(list[1].opacity._value,57);
      assert.deepEqual(list[2],before.layerEffects.gradientFillMulti[2]);
    }else{
      await assert.rejects(write);
      assert.deepEqual(f.events,mode==='corrupt'?['suspend','set','rollback']:[]);
      assert.deepEqual(f.native(),before);
    }
  }
  for(const mismatch of [false,true]){
    const f=fixture(),fx=f.native().layerEffects;
    fx.gradientFillMulti=[clone(fx.gradientFill),clone(fx.gradientFill)];delete fx.gradientFill;
    const first=clone(fx.gradientFillMulti[0]);
    const obs=await f.read();assert.equal(obs.overlays.length,2);
    const gradient=clone(obs.overlays[1]);gradient.options.angle=27.01;
    const write=()=>f.write(obs,gradient,{effect_gradient:{revision:obs.revision,index:1,gradient}});
    if(mismatch){
      fx.gradientFillMulti[0].mode._value='normal';
      await assert.rejects(write,/已改变/);assert.ok(!f.events.includes('set'));
    }else{
      await write();
      assert.deepEqual(f.native().layerEffects.gradientFillMulti[0],first);
      assert.equal(f.native().layerEffects.gradientFillMulti[1].angle._value,27.01);
      assert.equal(f.events.filter(x=>x==='commit').length,1);
    }
  }
  for(const [angle,stored] of [[359.99,-.01],[-359.99,.01],[270,-90],[-270,90],[181,-179],
      [-181,179],[180,180],[-180,-180],[360,0],[-360,0]]) {
    for(const stack of [false,true]){
      const f=fixture(),state=await f.labels.observeEffectGradient(f.target,stack,stack);
      const gradient=clone(state.gradient);gradient.options.angle=angle;
      f.flags.afterSet=(_,actual)=>{
        for(const item of actual.gradientFillMulti || [actual.gradientFill])
          item.angle._value=Math.max(-180,Math.min(180,item.angle._value));
      };
      const params=stack?{effect_gradient:{revision:state.revision,gradient,
        stack:[{...state.stack[0],gradient},{...state.stack[0],gradient}]}}:{};
      await f.write(state,gradient,params);
      const fx=f.native().layerEffects;
      for(const item of fx.gradientFillMulti || [fx.gradientFill])
        assert.ok(Math.abs(item.angle._value-stored)<1e-8);
      assert.equal(gradient.options.angle,angle);
    }
  }
  for(const [stored,accept] of [[15.009994506835938,true],[15,false]]) {
    const fine=fixture(),initial=await fine.read();
    const wanted={...initial.gradient,options:{...initial.gradient.options,angle:15.01}};
    fine.flags.storedAngle=stored;
    if(accept){
      await fine.write(initial,wanted);
      assert.deepEqual(fine.events,['suspend','set','commit']);
      assert.equal(fine.native().layerEffects.gradientFill.angle._value,stored);
    }else{
      await assert.rejects(fine.write(initial,wanted));
      assert.deepEqual(fine.events,['suspend','set','rollback']);
    }
  }
  const edit=observed=>({...observed.gradient,
    stops:observed.gradient.stops.map((s,i)=>i?{...s,rgb:[23,44,66]}:s),
    opacity_stops:observed.gradient.opacity_stops.map((s,i)=>i?{...s,opacity:36}:s),
    options:{...observed.gradient.options,angle:-30,offset_y:11}});
  const ready=fixture(),before=clone(ready.native()),observed=await ready.read();
  assert.equal(observed.available,true);
  assert.equal(observed.diagnostic,undefined);
  assert.deepEqual(ready.events,[]);
  assert.deepEqual(await ready.write(observed),{verified:true,count:0,placement_moves:0,target:ready.target});
  assert.deepEqual(ready.events,[]);
  assert.deepEqual(await ready.write(observed,edit(observed)),{verified:true,count:1,placement_moves:0,target:ready.target});
  assert.deepEqual(ready.events,['suspend','set','commit']);
  assert.deepEqual(ready.propertyReads,[]);
  for(const changed of [false,true]){
    const delayed=fixture(),start=await delayed.read();
    delayed.flags.afterCommit=doc=>{
      const states=doc.historyStates;
      let first=true;
      Object.defineProperty(doc,'historyStates',{get(){
        if(first){first=false;return states.slice(0,-1);}
        return states;
      }});
      if(changed)delayed.native().layerEffects.dropShadow.angle++;
    };
    const write=delayed.write(start,edit(start));
    if(changed)await assert.rejects(write,error=>error.resultUnknown===true);
    else assert.equal((await write).verified,true);
    assert.deepEqual(delayed.events,['suspend','set','commit']);
  }
  {
    const retry=fixture(),start=await retry.read();
    retry.flags.reject=true;
    retry.flags.rollbackReadBusy=2; // Both multiGet and its get-layer fallback.
    await assert.rejects(retry.write(start,edit(start)),error=>!error.resultUnknown && /native error/.test(error.message));
    assert.equal(retry.flags.rollbackReadBusy,0);
    assert.deepEqual(retry.events,['suspend','set','rollback']);
  }
  assert.deepEqual(ready.doc.historyStates.map(state=>state.id),[88,89,90,91]);
  const after=clone(ready.native()),oldEffect=before.layerEffects.gradientFill,newEffect=after.layerEffects.gradientFill;
  assert.deepEqual(newEffect.mode,oldEffect.mode);assert.deepEqual(newEffect.opacity,oldEffect.opacity);
  assert.deepEqual(after.adjustment,before.adjustment);assert.deepEqual(after.AGMStrokeStyleInfo,before.AGMStrokeStyleInfo);
  assert.deepEqual(after.layerEffects.dropShadow,before.layerEffects.dropShadow);
  assert.equal(newEffect.gradient.colors[1].color.red,23);assert.equal(newEffect.gradient.transparency[1].opacity._value,36);
  assert.deepEqual(newEffect.offset.horizontal,oldEffect.offset.horizontal);assert.equal(newEffect.offset.vertical._value,11);
  assert.equal(newEffect.angle._value,-30);
  await assert.rejects(ready.write(observed,edit(observed)),/已改变/);

  function nativeFixture(rootClass) {
    const f=fixture(),effects=f.native().layerEffects,fill=effects.gradientFill;
    // Native 24.0.1 readback uses RGB grain and omits interpolation for Classic.
    if(rootClass===undefined)delete effects._obj;
    else effects._obj=rootClass;
    effects.innerShadowMulti=[{_obj:'innerShadow',enabled:false}];
    effects.frameFXMulti=[{_obj:'frameFX',enabled:false}];
    fill.gradient.colors[0].color={...color(40.00000141561031),grain:72,blue:140};
    fill.gradient.colors[1].color={...color(200.00000327825546),grain:94,blue:104};
    fill.gradient.transparency[1].opacity._value=74.11764705882354;
    fill.offset.vertical=unit('percentUnit',0);
    return f;
  }
  for(const rootClass of ['null',undefined]) {
    const fixed=nativeFixture(rootClass),initial=clone(fixed.native()),observed=await fixed.read();
    assert.equal(observed.available,true);
    assert.equal(observed.gradient.method,'classic');
    assert.deepEqual(observed.gradient.stops.map(stop=>stop.rgb),[[40,72,140],[200,94,104]]);
    assert.deepEqual(fixed.events,[]);
    assert.deepEqual(fixed.propertyReads,[]);
    const gradient={...observed.gradient,stops:observed.gradient.stops.map((stop,index)=>
      index===1?{...stop,rgb:[213,stop.rgb[1],stop.rgb[2]]}:stop)};
    assert.equal((await fixed.write(observed,gradient)).verified,true);
    const wanted=clone(initial);
    wanted.layerEffects.gradientFill.gradient.colors[1].color.red=213;
    assert.deepEqual(fixed.native(),wanted);
    assert.equal(Object.hasOwn(fixed.native().layerEffects,'_obj'),rootClass!==undefined);
    assert.deepEqual(fixed.events,['suspend','set','commit']);
    assert.deepEqual(fixed.doc.historyStates.map(state=>state.id),[88,89,90,91]);
  }
  const failedClassless=nativeFixture(),originalClassless=clone(failedClassless.native());
  const classless=await failedClassless.read();
  failedClassless.flags.styleChanged=true;
  await assert.rejects(failedClassless.write(classless,edit(classless)),error=>
    !error.resultUnknown && /读回不符/.test(error.message));
  assert.deepEqual(failedClassless.events,['suspend','set','rollback']);
  assert.deepEqual(failedClassless.native(),originalClassless);
  assert.deepEqual(failedClassless.doc.historyStates.map(state=>state.id),[88,89,90]);

  const branched=fixture([88,89,90,91,92]),past=await branched.read();
  assert.equal((await branched.write(past,edit(past))).verified,true);
  assert.deepEqual(branched.doc.historyStates.map(state=>state.id),[88,89,90,93]);
  const capped=fixture(),atLimit=await capped.read();
  capped.flags.afterCommit=doc=>doc.historyStates.shift();
  assert.equal((await capped.write(atLimit,edit(atLimit))).verified,true);
  assert.deepEqual(capped.doc.historyStates.map(state=>state.id),[89,90,91]);

  // Snapshots stay pinned above the rolling list of normal history states.
  for(const snapshots of [1,2]) {
    const pinned=fixture([85,86,87,88,89,90]);
    pinned.doc.historyStates.forEach((state,i)=>{state.snapshot=i<snapshots;});
    const observed=await pinned.read();
    pinned.flags.afterCommit=doc=>doc.historyStates.splice(snapshots,1);
    assert.equal((await pinned.write(observed,edit(observed))).verified,true);
    assert.deepEqual(pinned.events,['suspend','set','commit']);
    assert.equal(pinned.doc.historyStates.at(-2).id,90);
  }
  for(const [start,count] of [[0,1],[2,1],[1,2]]) {
    const invalid=fixture([86,87,88,89,90]);
    invalid.doc.historyStates.forEach((state,i)=>{state.snapshot=i===0;});
    const observed=await invalid.read();
    invalid.flags.afterCommit=doc=>doc.historyStates.splice(start,count);
    await assert.rejects(invalid.write(observed,edit(observed)),error=>error.resultUnknown===true);
  }

  const unreadable=fixture([88,89]),unbound=await unreadable.read();
  await assert.rejects(unreadable.write(unbound,edit(unbound)),error=>
    !error.resultUnknown && /历史顺序不可确认/.test(error.message));
  assert.deepEqual(unreadable.events,[]);

  for(const unverifiedCommit of [
    doc=>{doc.historyStates.pop();doc.activeHistoryState.id=90;},
    doc=>{doc.historyStates.push({id:92});doc.activeHistoryState.id=92;},
    doc=>{doc.historyStates[1]={id:111};},
    doc=>{doc.historyStates.push({id:92});},
    doc=>{doc.historyStates=null;}
  ]) {
    const f=fixture(),observed=await f.read();
    f.flags.afterCommit=unverifiedCommit;
    await assert.rejects(f.write(observed,edit(observed)),error=>error.resultUnknown===true);
    assert.deepEqual(f.events,['suspend','set','commit']);
    assert.equal(f.native().layerEffects.gradientFill.gradient.colors[1].color.red,23);
    await assert.rejects(f.write(observed,edit(observed)),/已改变/);
    assert.deepEqual(f.events,['suspend','set','commit']);
  }

  const movedHistory=fixture(),beforeHistoryMove=await movedHistory.read();
  movedHistory.doc.activeHistoryState.id++;
  await assert.rejects(movedHistory.write(beforeHistoryMove,edit(beforeHistoryMove)),/已改变/);
  assert.deepEqual(movedHistory.events,[]);
  const historyReadRace=fixture();
  historyReadRace.flags.historyReadRace=true;
  await assert.rejects(historyReadRace.read(),/历史已改变/);
  assert.deepEqual(historyReadRace.events,[]);
  const historyLost=fixture(),known=await historyLost.read();
  historyLost.flags.reject=true;historyLost.flags.rollbackHistoryLost=true;
  await assert.rejects(historyLost.write(known,edit(known)),error=>error.resultUnknown===true);
  assert.deepEqual(historyLost.events,['suspend','set','rollback']);
  const branch=fixture(),originalBranch=await branch.read();
  branch.flags.reject=true;branch.flags.rollbackRedoAdded=true;
  await assert.rejects(branch.write(originalBranch,edit(originalBranch)),error=>error.resultUnknown===true);
  assert.deepEqual(branch.events,['suspend','set','rollback']);

  for(const [mutate,guard] of [
    [f=>{f.native().layerEffects.gradientFillMulti=[{}];},'multiple_gradient_effects'],
    [f=>{f.native().layerEffects._obj='null';f.native().layerEffects.gradientFillMulti=[{}];},'multiple_gradient_effects'],
    [f=>{const e=f.native().layerEffects;delete e._obj;e.gradientFillMulti=[{}];},'multiple_gradient_effects'],
    [f=>{const e=f.native().layerEffects;delete e._obj;delete e.gradientFill;},'gradient_fill_missing'],
    [f=>{f.native().layerEffects._obj=null;},'layer_effects_class'],
    [f=>{f.native().layerEffects._obj='never-return-private-file.ai';},'layer_effects_class'],
    [f=>{f.native().layerEffects.gradientFill.enabled=false;},'gradient_fill_inactive'],
    [f=>{f.native().layerFXVisible=false;},'layer_fx_hidden'],
    [f=>{delete f.native().layerEffects.gradientFill;},'gradient_fill_missing'],
    [f=>{f.native().layerEffects.gradientFill.scale._unit='pixelsUnit';},'scale_unit'],
    [f=>{f.native().layerEffects.gradientFill.gradient.gradientForm._value='colorNoise';},'gradient_form'],
    [f=>{f.native().layerEffects.gradientFill.gradient.colors[0].color.red=-1;},'color_channels'],
    [f=>{f.native().layerEffects.gradientFill.gradient.colors[0].midpoint=101;},'color_stop_details'],
  ]){
    const f=nativeFixture();mutate(f);
    const result=await f.read();
    assert.equal(result.available,false);
    assert.equal(result.diagnostic.guard,guard);
    assert.equal(result.diagnostic.route,'multiGet');
    assert.equal(result.diagnostic.property_get.status,'returned');
    assert.equal(f.propertyReads.length,1);
    assert.deepEqual(f.events,[]);
    assert.ok(!JSON.stringify(result).includes('never-return-private-file.ai'));
    assert.ok(!JSON.stringify(result).includes('Fixture.psd'));
    assert.ok(!JSON.stringify(result).includes('Original'));
  }
  const omitted=fixture();
  omitted.flags.missingEffects=true;
  const omission=await omitted.read();
  assert.equal(omission.available,false);
  assert.equal(omission.diagnostic.guard,'layer_effects_missing');
  assert.deepEqual(omission.diagnostic.row.missing,['layerEffects']);
  assert.equal(omission.diagnostic.property_get.effects.fill_class,'gradientFill');
  assert.deepEqual(omission.diagnostic.property_get.effects.colors.items[0].channels,
    {red:'valid',grain:'valid',blue:'valid'});
  assert.deepEqual(omitted.events,[]);
  const legacyDiagnostic=fixture();
  legacyDiagnostic.flags.compat=true;
  legacyDiagnostic.flags.propertyFailure=true;
  legacyDiagnostic.native().layerFXVisible=false;
  const fallback=await legacyDiagnostic.read();
  assert.equal(fallback.diagnostic.route,'get-layer');
  assert.equal(fallback.diagnostic.row.layer_fx_visible,false);
  assert.deepEqual(fallback.diagnostic.property_get,{status:'get_exception'});
  for(const race of ['historyPropertyRace','selectionPropertyRace']){
    const f=fixture();
    f.flags.missingEffects=true;
    f.flags[race]=true;
    await assert.rejects(f.read(),/历史已改变|目标已改变/);
    assert.deepEqual(f.events,[]);
  }
  for(const mutate of [f=>{f.native().layerEffects.gradientFill.opacity._value=56;},
    f=>{f.native().AGMStrokeStyleInfo.strokeEnabled=false;},f=>{f.parent.locked=true;},
    f=>{f.parent.layers.reverse();},f=>{f.doc.activeLayers.push(f.sibling);},
    f=>{f.app.activeDocument={...f.doc,id:88};}]){
    const f=fixture(),v=await f.read();mutate(f);await assert.rejects(f.write(v,edit(v)));assert.deepEqual(f.events,[]);
  }
  const expired=fixture(),old=await expired.read();
  await assert.rejects(expired.write(old,edit(old),{expires_at_ms:Date.now()-1}),/过期/);
  assert.deepEqual(expired.events,[]);
  const mismatchCases=[
    ['styleChanged',{protected_effect_matches:false},trace=>
      assert.deepEqual(trace.protected_effect.gradient_fill,[{field:'mode',change:'changed'}])],
    ['fillChanged',{layer_fields_match:false},trace=>
      assert.deepEqual(trace.layer_fields,{identity_changed:false,fields:[{field:'adjustment',change:'changed'}]})],
    ['paintChanged',{paint_matches:false},trace=>
      assert.deepEqual(trace.paint.colors,{count_changed:false,items:[{index:1,fields:[{field:'rgb',change:'changed'}]}]})],
    ['guardChanged',{paint_matches:false,layer_fields_match:false,protected_effect_matches:null},trace=>
      assert.deepEqual(trace.paint,{guard:'layer_fx_hidden'})],
    ['privateChanged',{protected_effect_matches:false},trace=>
      assert.deepEqual(trace.protected_effect.layer_effects,[{field:'other',change:'changed'}])],
    ['cancelAfterWrite',{cancelled:true}],
    ['expireAfterWrite',{expired:true}]
  ];
  for(const [flag,changes,check] of mismatchCases) {
    const f=fixture(),v=await f.read(),initial=clone(f.native());f.flags[flag]=true;
    let trace;
    const io={reportEffectWriteMismatch:diagnostic=>{trace=diagnostic;}};
    const request=flag!=='expireAfterWrite'?f.write(v,edit(v),{},io):
      f.labels.setLabel({command:'gradient.effect',target:f.target,
        get expires_at_ms(){return Date.now()+(f.events.includes('set')?-1:5000);},
        effect_gradient:{revision:v.revision,gradient:edit(v)}},io);
    await assert.rejects(request,error=>{
      assert.equal(!!error.resultUnknown,false);
      assert.match(error.message,/读回不符/);
      for(const [key,value] of Object.entries({schema:1,route:'multiGet',expired:false,cancelled:false,
        paint_matches:true,layer_fields_match:true,protected_effect_matches:true,...changes}))
        assert.equal(trace[key],value);
      check?.(trace);
      assert.doesNotMatch(JSON.stringify(trace),/private-arbitrary-field|PRIVATE_UNRELATED_TEXT|Fixture\.psd/);
      return true;
    });
    assert.deepEqual(f.events,['suspend','set','rollback']);assert.deepEqual(f.native(),initial);
    assert.deepEqual(f.propertyReads,[]);
  }
  const rejection=fixture(),rejected=await rejection.read(),beforeRejection=clone(rejection.native());
  rejection.flags.reject=true;
  let reported=0;
  await assert.rejects(rejection.write(rejected,edit(rejected),{},
    {reportEffectWriteMismatch:()=>{reported++;}}),error=>!error.resultUnknown && /native error/.test(error.message));
  assert.equal(reported,0);
  assert.deepEqual(rejection.events,['suspend','set','rollback']);
  assert.deepEqual(rejection.native(),beforeRejection);

  const unverified=fixture(),prior=await unverified.read();
  unverified.flags.styleChanged=true;unverified.flags.rollbackLost=true;
  let unknownTrace;
  await assert.rejects(unverified.write(prior,edit(prior),{},
    {reportEffectWriteMismatch:trace=>{unknownTrace=trace;}}),error=>error.resultUnknown===true);
  assert.equal(unknownTrace.protected_effect_matches,false);
  assert.deepEqual(unverified.events,['suspend','set','rollback']);
  for(const flag of ['commitLost','rollbackLost','rollbackIncomplete']) {
    const f=fixture(),v=await f.read();f.flags[flag]=true;f.flags.reject=flag!=='commitLost';
    await assert.rejects(f.write(v,edit(v)),error=>error.resultUnknown===true);
    assert.equal(f.events.filter(x=>x==='set').length,1);
  }
  const legacy=fixture();legacy.flags.compat=true;const v=await legacy.read();
  assert.equal((await legacy.write(v,edit(v))).verified,true);

  // PS 24.1+ / 25.x live preview for layer gradient overlay via ps.core.redrawDocument.
  for(const change of ['document','selection','lock','sibling','shadow','stroke','ancestor','order']){
    const f=fixture(),initial=clone(f.native());
    f.ps.core.redrawDocument=async()=>{};
    const obs=await f.labels.observeEffectGradient(f.target,true);
    const stroke={kind:'solid',enabled:false,width:0,rgb:[0,0,0]};
    const paint={revision:obs.revision,fill:obs.gradient,stroke};
    const frame=edit(obs);
    const stack=[{...obs.stack[0],gradient:frame,opacity:92,mode:'linearBurn'},...Array(4).fill(obs.stack[0])];
    const key={id:'moving',session:'test',token:'tok'};
    let reads=0,acks=0;
    await assert.rejects(f.labels.setLabel({...key,command:'shape.preview',target:f.target,
      expires_at_ms:Date.now()+5000,paint,effect_index:0,effect_stack_v1:true},{
      read:async()=>({...key,seq:++reads,phase:reads===1?'preview':'commit',lease_until_ms:Date.now()+4000,
        paint:{...paint,fill:frame,effect_stack:stack}}),
      applied:async()=>{
        acks++;
        if(change==='document')f.app.activeDocument={...f.doc,id:19};
        if(change==='selection')f.doc.activeLayers=[f.sibling];
        if(change==='lock')f.anchor.allLocked=true;
        if(change==='sibling')f.native().layerEffects.gradientFillMulti[4].gradient.name='outside';
        if(change==='shadow')f.native().layerEffects.dropShadow.angle++;
        if(change==='stroke')f.native().AGMStrokeStyleInfo.strokeEnabled=false;
        if(change==='ancestor')f.parent.positionLocked=true;
        if(change==='order')f.parent.layers.reverse();
      }
    }));
    assert.equal(acks,1);
    assert.equal(reads,2);
    assert.equal(f.events.filter(e=>e==='set').length,1);
    assert.equal(f.events.filter(e=>e==='rollback').length,1);
    assert.ok(!f.events.includes('commit'));
    assert.deepEqual(f.native(),initial);
  }
  {
    const noRedraw=fixture();
    assert.equal((await noRedraw.labels.observeEffectGradient(noRedraw.target,true)).live_preview,undefined);
    for(const multiple of [false,true])for(const mode of ['cancel','commit','expiry']){
      const f=fixture();
      const redraws=[];
      f.ps.core.redrawDocument=async opts=>{redraws.push(opts.documentID);f.events.push('redraw');};
      const obs=await f.labels.observeEffectGradient(f.target,true);
      assert.equal(obs.live_preview,true);
      f.doc.mode='CMYKColor';
      assert.equal((await f.labels.observeEffectGradient(f.target,true)).live_preview,undefined);
      f.doc.mode='RGBColor';
      const freshObs=await f.labels.observeEffectGradient(f.target,true);
      assert.equal(freshObs.live_preview,true);
      const initial=clone(f.native());
      const stroke={kind:'solid',enabled:false,width:0,rgb:[0,0,0]};
      const basePaint={revision:freshObs.revision,fill:freshObs.gradient,stroke};
      const frame1=edit(freshObs);frame1.options.angle=63;
      const frame2=edit(freshObs);frame2.options.angle=125;
      const base=freshObs.stack[0];
      const stack=(gradient,opacity)=>multiple?
        [{...base,gradient,opacity,mode:'linearBurn'},base,base,{...base,gradient:frame1},base]:
        [{...base,gradient}];
      f.flags.roundOverlayOpacity=multiple;
      const packets=[
        {id:'p1',session:'test',token:'tok',seq:1,phase:'preview',lease_until_ms:Date.now()+4000,
          paint:{revision:freshObs.revision,fill:frame1,stroke,effect_stack:stack(frame1,92)}},
        mode==='cancel'
          ? {id:'p1',session:'test',token:'tok',seq:2,phase:'cancel',lease_until_ms:Date.now()+4000,paint:basePaint}
          : {id:'p1',session:'test',token:'tok',seq:2,phase:'commit',lease_until_ms:Date.now()+4000,
              paint:{revision:freshObs.revision,fill:frame2,stroke,effect_stack:stack(frame2,93)}}
      ];
      if(mode==='expiry')packets[1].lease_until_ms=Date.now()-1;
      if(multiple){
        const last=packets.pop();
        for(let n=1;n<=32;n++){
          const p=clone(packets[0]);
          p.seq=1+3*n;
          p.paint.fill.options.angle=p.paint.effect_stack[0].gradient.options.angle=73.82+n;
          p.paint.effect_stack[0].opacity=n%2?92:91;
          p.paint.effect_stack[3].gradient.options.angle=-.48-n;
          packets.push(p);
          if(n%8===0)packets.push(clone(p));
        }
        packets.push({...last,seq:100});
      }
      let idx=0;
      const receipts=[];
      const io={
        read:async()=>packets[Math.min(idx++,packets.length-1)],
        applied:async value=>{receipts.push(value);}
      };
      // Reject mixed gradient_view_v1 on a redrawDocument host.
      await assert.rejects(f.labels.setLabel({command:'shape.preview',id:'p1',session:'test',token:'tok',
        target:f.target,expires_at_ms:Date.now()+5000,paint:basePaint,effect_index:0,effect_stack_v1:true,
        gradient_view_v1:true},io),/预览能力未确认/);
      idx=0;
      // Count scheduled waits rather than timing CI. Only the four repeated
      // sequence numbers should need a delay while new frames are queued.
      const timer=global.setTimeout,waits=[];
      let outcome;
      try {
        global.setTimeout=(fn,ms,...args)=>{waits.push(ms);return timer(fn,ms,...args);};
        outcome=await f.labels.setLabel({command:'shape.preview',id:'p1',session:'test',token:'tok',
          target:f.target,expires_at_ms:Date.now()+5000,paint:basePaint,effect_index:0,effect_stack_v1:true},io);
      } finally {global.setTimeout=timer;}
      assert.equal(waits.length,multiple?4:0);
      assert.ok(waits.every(ms=>ms>0));
      assert.equal(f.flags.previewReads+(f.flags.pairs || 0),2*((multiple?33:1)+(mode==='commit'?1:0)));
      assert.equal(outcome.verified,true);
      assert.deepEqual(receipts.map(v=>v.seq),multiple?Array.from({length:33},(_,i)=>1+3*i):[1]);
      assert.equal(receipts[0].redraw_method,'core.redrawDocument');
      assert.equal(receipts[0].redraw_completed,true);
      assert.ok(redraws.length>=2 && redraws.every(id=>id===7));
      if(mode!=='commit'){
        assert.equal(outcome.preview.reason,mode==='expiry'?'lease-expired':'cancel');
        assert.equal(outcome.cancelled,true);
        assert.equal(outcome.rollback_verified,true);
        assert.deepEqual(f.native(),initial);
      }else if(multiple){
        const list=f.native().layerEffects.gradientFillMulti;
        assert.equal(list.length,5);
        assert.equal(list[0].opacity._value,93);
        assert.equal(list[0].mode._value,'linearBurn');
        assert.equal(list[0].angle._value,125);
        assert.equal(list[3].angle._value,63);
        for(const i of [1,2,4])assert.deepEqual(list[i],initial.layerEffects.gradientFill);
        assert.deepEqual(f.native().layerEffects.dropShadow,initial.layerEffects.dropShadow);
      }else{
        assert.equal(outcome.count,1);
        assert.equal(f.native().layerEffects.gradientFill.angle._value,125);
      }
    }
  }
  // PS 23.x / 24.0.x large canvas (3200x2000 @ 33.3% zoom) pure UXP zoom-pulse live preview without .8li filter.
  {
    const f=fixture();
    f.doc.width=3200;f.doc.height=2000;
    const origBatchPlay=f.ps.action.batchPlay.bind(f.ps.action);
    let currentZoom=1/3;
    const matrix=[2.999062792877226,0,0,2.998500749625187,-701.78,-386.8];
    f.ps.action.batchPlay=async(descriptors,opts={})=>{
      const hasZoom=descriptors.some(d=>d._obj==='get' && d._target?.[0]?._property==='zoom');
      if(!hasZoom)return origBatchPlay(descriptors,opts);
      const out=[];
      for(const d of descriptors){
        if(d._obj==='set' && d._target?.[0]?._property==='zoom'){
          currentZoom=d.to.zoom._value;out.push({});
        }else if(d._obj==='get' && d._target?.[0]?._property==='viewTransform'){
          out.push({viewTransform:matrix});
        }else if(d._obj==='get' && d._target?.[0]?._property==='zoom'){
          out.push({zoom:unit('percentUnit',currentZoom)});
        }else if(d._obj==='set' && d._target?.[0]?._property==='layerEffects'){
          out.push(...await origBatchPlay([d],opts));
        }else{
          throw Error('Unexpected descriptor in pure pulse mode: '+JSON.stringify(d));
        }
      }
      return out;
    };
    const labels=createLabels(f.ps,'test',{legacyPreview:true,nativeGradientView:true});
    const obs=await labels.observeEffectGradient(f.target,true);
    const stroke={kind:'solid',enabled:false,width:0,rgb:[0,0,0]};
    const basePaint={revision:obs.revision,fill:obs.gradient,stroke};
    const frame1=edit(obs);frame1.options.angle=52.5;
    const packets=[
      {id:'p-big',session:'test',token:'tok',seq:1,phase:'preview',lease_until_ms:Date.now()+4000,
        paint:{revision:obs.revision,fill:frame1,stroke,effect_stack:[{...obs.stack[0],gradient:frame1}]}},
      {id:'p-big',session:'test',token:'tok',seq:2,phase:'cancel',lease_until_ms:Date.now()+4000,paint:basePaint}
    ];
    let idx=0;const receipts=[];
    const io={gradientView:true,gradientViewPulse:true,gradientViewExtended:true,
      read:async()=>packets[Math.min(idx++,packets.length-1)],
      applied:async v=>{receipts.push(v);}};
    const outcome=await labels.setLabel({command:'shape.preview',id:'p-big',session:'test',token:'tok',
      target:f.target,expires_at_ms:Date.now()+5000,paint:basePaint,effect_index:0,effect_stack_v1:true,
      gradient_view_v1:true,gradient_view_pulse_v1:true,gradient_view_extended_v1:true},io);
    assert.equal(outcome.verified,true);
    assert.equal(outcome.rollback_verified,true);
    assert.equal(receipts.length,1);
    assert.equal(receipts[0].redraw_method,'uxp.zoomPulse');
    assert.ok(Math.abs(currentZoom-1/3)<1e-6);
  }
  console.log('UXP gradient overlay fixed target, protected style, single history and rollback passed');
}
main().then(async()=>{
  for(const route of ['held','folder','path','fallback','lost','combined','combined-lost'])await verifyDurableReceipt(false,true,route);
  await verifyDurableReceipt(false);
  await verifyDurableReceipt(true);
  console.log('UXP production overlay dispatcher preserves both durable failure diagnostics across a frozen host error');
}).catch(error=>{console.error(error);process.exitCode=1;});
