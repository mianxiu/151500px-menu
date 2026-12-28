const assert=require('node:assert/strict');
const createLabels=require('../uxp/offline-probe/labels.js');
const {createPaintClipboard}=require('../uxp/offline-probe/src/clipboard.js');
const createShapePaint=require('../uxp/offline-probe/src/shape-gradient.js');
const copy=v=>JSON.parse(JSON.stringify(v));
function fixture(n=3,hostVersion){
 let nativeEffects=null;
 let ids=[1],active=1,store=new Map(),histories=0,rollbacks=0,writes=0,pathReads=0,treeReads=0,backup,failAt=0,cancel=false,failedRollback=false;
  let selectCalls=0,combinedReads=0,countReads=0,contextReads=0,commits=0,drift=0,afterWrite=null,onSuspend=null;
  let commitReads,rollbackReads;
  const getterReads={documents:0,activeDocument:0,activeLayers:0};
  for(let id=1;id<=n;id++)store.set(id,{layerID:id,layerKind:4,hasVectorMask:true,parentLayerID:-1,itemIndex:n-id+1,
   layerSection:{_value:'layerSectionContent'},
  layerLocking:{protectAll:false,protectComposite:false,protectPosition:false,protectTransparency:false},name:'shape'+id,
  adjustment:[{_obj:'gradientLayer',angle:{_unit:'angleUnit',_value:27+id},gradient:{colors:[{color:{red:20*id}},{color:{red:250}}],transparency:[{opacity:43}]} }],
  AGMStrokeStyleInfo:{_obj:'strokeStyle',strokeStyleVersion:2,strokeEnabled:true,fillEnabled:true,strokeStyleLineWidth:{_unit:'pixelsUnit',_value:id},strokeStyleLineDashSet:[2,3],strokeStyleContent:{_obj:'solidColorLayer',color:{red:10*id}}},
  vectorMaskFeather:id+.1234,vectorMaskDensity:210-id,layerEffects:{shadow:id},hasUserMask:true,userMaskFeather:2,
  testPath:{shape:id,nodes:[1,2,3]}});
  const layers=[...store.keys()].map(id=>({id,kind:'gradient'}));
  const doc={id:7,mode:'RGB',bitsPerChannel:8,layers,get activeLayers(){
    getterReads.activeLayers++;return ids.map(id=>layers[id-1]);
  }};
 const capture=async()=>({session:'s',document_id:doc.id,active_layer_id:active,layer_ids:ids.slice().sort((a,b)=>a-b)});
  const ps={constants:{DocumentMode:{RGB:'RGB'},BitsPerChannelType:{EIGHT:8,SIXTEEN:16},
     LayerKind:{GROUP:'group',GRADIENTFILL:'gradient'}},
   app:{get activeDocument(){getterReads.activeDocument++;return doc;},get documents(){getterReads.documents++;return [doc];}},
  core:{executeAsModal:async fn=>fn({get isCancelled(){return cancel;},hostControl:{
    suspendHistory:async()=>{histories++;backup={document:doc.id,store:copy([...store]),ids:ids.slice(),active};onSuspend?.();return 1;},
    resumeHistory:async(h,commit)=>{
      if(commit){commits++;commitReads={...getterReads};return;}
      rollbacks++;rollbackReads={...getterReads};
      if(failedRollback)throw Error('rollback unavailable');
      store=new Map(copy(backup.store));doc.id=backup.document;ids=backup.ids;active=backup.active;
    }
  }})},action:{batchPlay:async commands=>{
   if(commands[0]._obj==='multiGet' && commands.some(command=>command._obj==='get' && command._target[0]._property==='pathContents'))combinedReads++;
   return commands.map(c=>{
   const id=(c._target?._ref??c._target)?.find(v=>v._ref==='layer')?._id;
    if(c._obj==='multiGet' && id===undefined)return {list:copy([...store.values()])};
   if(c._obj==='multiGet')return Object.fromEntries(c.extendedReference[0].filter(k=>k in store.get(id)).map(k=>[k,copy(store.get(id)[k])]));
   if(c._obj==='get' && c._target[0]._property==='numberOfLayers'){countReads++;return {numberOfLayers:store.size};}
    if(c._obj==='get' && c._target[0]._property==='hasBackgroundLayer')return {hasBackgroundLayer:false};
    if(c._obj==='get' && c._target[0]._property==='layerID')return {layerID:active};
   if(c._obj==='get' && c._target[0]._property==='pathContents'){pathReads++;return {pathContents:copy(store.get(id).testPath)};}
   if(c._obj==='get')return copy(store.get(id));
   if(c._obj==='select'){selectCalls++;active=id;if(c.selectionModifier)ids.push(id);else ids=[id];return {};}
   if(c._obj==='copyEffects'){nativeEffects=copy(store.get(active).layerEffects);return {};}
   if(c._obj==='pasteEffects'){
    if(++writes===failAt)return {_obj:'error',message:'native style paste failed'};
    store.get(active).layerEffects=copy(nativeEffects);return {};
   }
   if(c._obj==='set'){
    writes++;if(failAt===writes)return {_obj:'error',message:'injected failure'};
    const row=store.get(active),fill=c.to._obj==='shapeStyle'?c.to.fillContents:c.to;
    if(fill)row.adjustment=[copy(fill)];
    if(c.to.strokeStyle){
      row.AGMStrokeStyleInfo=copy(c.to.strokeStyle);
      if(!row.AGMStrokeStyleInfo.strokeEnabled && !row.AGMStrokeStyleInfo.strokeStyleLineDashSet)
        row.AGMStrokeStyleInfo.strokeStyleLineDashSet=[];
    }
    else if(c.to._obj==='shapeStyle' && !row.AGMStrokeStyleInfo)row.AGMStrokeStyleInfo={
      _obj:'strokeStyle',strokeEnabled:false,fillEnabled:true,strokeStyleLineWidth:{_unit:'pointsUnit',_value:1}};
    if(drift){ids=[drift];active=drift;}
    if(afterWrite)afterWrite(row,store);
    return {};
   }
   throw Error(c._obj);
  });}}};
 const tree=async()=>{treeReads++;return {rows:[...store.keys()].map(id=>({layerID:id,parentLayerID:-1})),groups:new Map([...store.keys()].map(id=>[id,false]))};};
 const context=()=>{contextReads++;return {kind:'shape-fill'};};
 const api=createPaintClipboard(ps,'s',capture,context,tree,createShapePaint(ps,'s',capture,context));
  const labels=hostVersion?createLabels(ps,'s',{hostVersion}):null;
 async function run(command,extra={},deferFillFeedback=false){
   const request={command,target:await capture(),expires_at_ms:Date.now()+10000,...extra};
   return labels?labels.setLabel(request,null,deferFillFeedback):api.execute(request,deferFillFeedback);
 }
 return {api,run,select(v){ids=v.slice();active=v.at(-1);},row:id=>store.get(id),pathReads:()=>pathReads,treeReads:()=>treeReads,countReads:()=>countReads,
  state:()=>({histories,commits,rollbacks,writes,contextReads,selectCalls,combinedReads,data:copy([...store]),ids:ids.slice(),active}),
   getterReads:()=>({...getterReads}),resetGetterReads:()=>Object.keys(getterReads).forEach(key=>getterReads[key]=0),
   commitReads:()=>commitReads,rollbackReads:()=>rollbackReads,whenHistoryOpens(fn){onSuspend=fn;},
  fail(n,rollback=false){failAt=n;failedRollback=rollback;},driftTo(id){drift=id;},alterWrite(fn){afterWrite=fn;},cancel(v){cancel=v;},doc};
}

async function checkedFillFixture(hostVersion='24.0.1'){
 const f=fixture(3,hostVersion);
 await f.run('shape.copyFill');
 f.select([2]);f.resetGetterReads();
 return f;
}

async function testSingleFillCapture(){
 const optimized=await checkedFillFixture();
 const verified=await optimized.run('shape.pasteFill',{},true);
 assert.equal(verified.verified,true);
 assert.deepEqual(optimized.commitReads(),{documents:6,activeDocument:14,activeLayers:12},
   'Six checkpoints keep both DOM observations and skip the generic dispatch read');
 assert.equal(optimized.state().histories,1);
 assert.equal(optimized.state().commits,1);
 assert.equal(optimized.state().writes,1);

 const generic={documents:12,activeDocument:20,activeLayers:18};
 const direct=await checkedFillFixture();
 await direct.run('shape.pasteFill',{deferFillFeedback:true});
 assert.deepEqual(direct.commitReads(),generic,'A request field cannot select the internal route');
 // The DOM route is selected by capability since 0.4.786. Every version
 // still needs all six capture checks and the private dispatch flag.
 for(const version of ['23.3.1','24.0.2','25.5.1','26.0.0']){
   const otherHost=await checkedFillFixture(version);
   await otherHost.run('shape.pasteFill',{},true);
   assert.deepEqual(otherHost.commitReads(),optimized.commitReads());
   assert.equal(otherHost.state().writes,1);
   const ordinary=await checkedFillFixture(version);
   await ordinary.run('shape.pasteFill');
   assert.deepEqual(ordinary.commitReads(),generic);
 }

 const multi=await checkedFillFixture();
 multi.select([2,3]);
 const multiResult=await multi.run('shape.pasteFill',{},true);
 assert.equal(multiResult.count,2);
 assert.equal(multiResult.paint_paste_timing,undefined);

 const locked=await checkedFillFixture();
 locked.row(2).layerLocking.protectAll=true;
 await assert.rejects(locked.run('shape.pasteFill',{},true),/形状或祖先已锁定/);
 assert.equal(locked.state().histories,0);
 assert.equal(locked.state().writes,0);

 for(const change of [f=>{f.doc.id=8;},f=>f.select([3]),f=>f.select([2,3])]){
   const f=await checkedFillFixture();
   const before=f.state();
   f.whenHistoryOpens(()=>change(f));
   await assert.rejects(f.run('shape.pasteFill',{},true),/形状粘贴目标已改变/);
   assert.equal(f.state().writes,0,'Changed target after history opens must stop before the ordinal set');
   assert.equal(f.state().rollbacks,1);
   assert.deepEqual(f.state().data,before.data);
   assert.deepEqual(f.state().ids,before.ids);
   const observed=f.getterReads(),prior=f.rollbackReads();
   assert.deepEqual(Object.fromEntries(Object.entries(observed).map(([key,count])=>[key,count-prior[key]])),
     {documents:4,activeDocument:7,activeLayers:6},'Rollback retains both of its generic capture checks');
 }
 for(const rollbackFails of [false,true]){
   const f=await checkedFillFixture(),before=f.state();
   f.alterWrite(row=>{row.testPath.nodes[1]=2.25;});
   f.fail(0,rollbackFails);
   await assert.rejects(f.run('shape.pasteFill',{},true),e=>rollbackFails?e.resultUnknown===true:!e.resultUnknown);
   assert.equal(f.state().commits,0);
   assert.equal(f.state().rollbacks,1);
   if(!rollbackFails)assert.deepEqual(f.state().data,before.data);
 }
}

async function main(){
 await testSingleFillCapture();
 for(const n of [1,2,8,128]){
  const f=fixture(n);assert(!f.api.available());await assert.rejects(f.run('shape.pastePaint'),/先复制/);
  const pathsBeforeCopy=f.pathReads(),treesBeforeCopy=f.treeReads();
  await f.run('shape.copyPaint');assert(f.api.available());assert.equal(f.state().histories,0);assert.equal(f.pathReads(),pathsBeforeCopy);
  assert.equal(f.treeReads(),treesBeforeCopy,'Copy on a root shape does not scan unrelated layers');
  const original=f.state(),wanted=copy(f.row(1));f.select(Array.from({length:n},(_,i)=>i+1));
  const result=await f.run('shape.pastePaint');assert.equal(result.count,n);assert.equal(f.state().histories,1);assert.equal(f.state().rollbacks,0);assert.equal(f.pathReads()-pathsBeforeCopy,2*n);
  if(n===1){assert.equal(f.state().selectCalls,0);assert.equal(f.state().combinedReads,2);assert.equal(f.countReads(),2);assert.equal(f.treeReads(),0);}
  else{assert.equal(f.countReads(),0);assert.equal(f.treeReads(),2);}
  for(let id=1;id<=n;id++){const row=f.row(id),old=original.data.find(([key])=>key===id)[1];assert.deepEqual(row.adjustment,wanted.adjustment);assert.deepEqual(row.AGMStrokeStyleInfo,wanted.AGMStrokeStyleInfo);for(const key of ['name','layerEffects','vectorMaskFeather','vectorMaskDensity','userMaskFeather'])assert.deepEqual(row[key],old[key]);}
 }
 for(const part of ['Fill','Stroke','StrokeColor','FillStyle']){
  const f=fixture(),source=copy(f.row(1)),dest=copy(f.row(2));
  await f.run('shape.copy'+part);f.select([2]);await f.run('shape.paste'+part);
  const actual=f.row(2);
  assert.deepEqual(actual.adjustment,['Fill','FillStyle'].includes(part)?source.adjustment:dest.adjustment);
  assert.deepEqual(actual.layerEffects,part==='FillStyle'?source.layerEffects:dest.layerEffects);
  const stroke=part==='Stroke'?source.AGMStrokeStyleInfo:copy(dest.AGMStrokeStyleInfo);
  if(part==='StrokeColor')stroke.strokeStyleContent.color=source.AGMStrokeStyleInfo.strokeStyleContent.color;
  assert.deepEqual(actual.AGMStrokeStyleInfo,stroke);
  assert.equal(f.state().histories,1);assert.equal(f.treeReads(),0);
 }
 const plain=fixture();plain.row(1).hasVectorMask=plain.row(2).hasVectorMask=false;
 delete plain.row(1).AGMStrokeStyleInfo;delete plain.row(2).AGMStrokeStyleInfo;
 await plain.run('shape.copyFill');plain.select([2]);
 const ordinary=await plain.run('shape.pasteFill',{deferFillFeedback:true});
 assert.equal(ordinary.selection_context.kind,'shape-fill');
 assert.equal(ordinary.paint_paste_timing,undefined,'Request data does not select the internal feedback shortcut');
 assert.deepEqual(plain.row(1).adjustment,plain.row(2).adjustment);assert.equal(plain.pathReads(),0);assert.equal(plain.treeReads(),0);
 const deferred=fixture();
 await deferred.run('shape.copyFill');deferred.select([2]);
 const beforeDeferred=deferred.state(),oldDestination=copy(deferred.row(2));
 const filled=await deferred.run('shape.pasteFill',{},true);
 assert.equal(filled.selection_context,undefined);
 assert.equal(filled.verified,true);assert.equal(filled.count,1);assert.equal(filled.placement_moves,0);
 assert.equal(filled.paint_paste_timing.feedback_prepare_ms,0);
 for(const phase of ['modal_wait_ms','before_snapshot_ms','prepare_write_ms','history_open_ms','write_ms','after_snapshot_ms','history_commit_ms'])
  assert.ok(Number.isFinite(filled.paint_paste_timing[phase]) && filled.paint_paste_timing[phase]>=0,phase);
 assert.deepEqual(deferred.row(2),{...oldDestination,adjustment:copy(deferred.row(1).adjustment)});
 assert.equal(deferred.state().contextReads,beforeDeferred.contextReads);
 assert.equal(deferred.state().histories,1);assert.equal(deferred.state().commits,1);
 assert.equal(deferred.state().writes,1);assert.equal(deferred.pathReads(),2);
 const corruptFill=fixture();
 await corruptFill.run('shape.copyFill');corruptFill.select([2]);const originalFill=corruptFill.state();
 corruptFill.alterWrite(row=>{row.testPath.nodes[1]=2.25;});
 await assert.rejects(corruptFill.run('shape.pasteFill',{},true),/读回不符/);
 assert.equal(corruptFill.state().commits,0);assert.equal(corruptFill.state().rollbacks,1);
 assert.equal(corruptFill.state().contextReads,originalFill.contextReads);
 assert.deepEqual(corruptFill.state().data,originalFill.data);
 const multiFill=fixture();await multiFill.run('shape.copyFill');multiFill.select([2,3]);
 const multi=await multiFill.run('shape.pasteFill',{},true);
 assert.equal(multi.selection_context.kind,'shape-fill');
 assert.equal(multi.paint_paste_timing,undefined);
 const legacyPaste=fixture();await legacyPaste.run('shape.copyPaint');legacyPaste.select([2]);delete legacyPaste.row(2).itemIndex;
 await legacyPaste.run('shape.pastePaint');assert.equal(legacyPaste.treeReads(),2,'Older descriptors preserve full before-and-after snapshots');
 for(const change of [
   row=>{row.testPath.nodes[1]=2.25;},
   row=>{row.vectorMaskFeather+=.01;},
   row=>{row.itemIndex=1;},
   (row,store)=>{row.parentLayerID=3;store.get(3).layerSection={_value:'layerSectionStart'};},
   (row,store)=>{store.delete(3);}
 ]){
  const f=fixture();await f.run('shape.copyPaint');f.select([2]);const before=f.state();f.alterWrite(change);
  await assert.rejects(f.run('shape.pastePaint'),error=>!error.resultUnknown && /读回不符/.test(error.message));
  assert.equal(f.state().rollbacks,1);assert.equal(f.state().writes,1);assert.equal(f.treeReads(),0);
  assert.deepEqual(f.state().data,before.data);
 }
 const combined=fixture();await combined.run('shape.copyFillStyle');combined.select([2]);combined.fail(2);
 const beforeCombined=combined.state();await assert.rejects(combined.run('shape.pasteFillStyle'));
 assert.deepEqual(combined.state().data,beforeCombined.data);
 const changed=fixture();await changed.run('shape.copyPaint');changed.select([2]);
 const beforeDrift=changed.state();changed.driftTo(3);
 await assert.rejects(changed.run('shape.pastePaint'),/目标已改变/);
 assert.equal(changed.state().rollbacks,1);assert.equal(changed.state().writes,1);
 assert.deepEqual(changed.state().data,beforeDrift.data);assert.deepEqual(changed.state().ids,beforeDrift.ids);
 const nested=fixture();nested.row(1).parentLayerID=2;
 nested.row(2).layerSection={_value:'layerSectionStart'};nested.row(2).layerLocking.protectAll=true;
 await assert.rejects(nested.run('shape.copyPaint'),/祖先已锁定/);assert(!nested.api.available());
 nested.row(2).layerLocking.protectAll=false;
 await nested.run('shape.copyPaint');assert(nested.api.available());assert.equal(nested.treeReads(),0);
 const legacy=fixture();delete legacy.row(1).parentLayerID;
 await legacy.run('shape.copyPaint');assert(legacy.api.available());assert.equal(legacy.treeReads(),1);
 for(const rollbackFails of [false,true]){
  const f=fixture();await f.run('shape.copyPaint');f.select([2,3]);const before=f.state();f.fail(2,rollbackFails);
  await assert.rejects(f.run('shape.pastePaint'),e=>rollbackFails?e.resultUnknown===true:!e.resultUnknown);
  assert.equal(f.state().writes,2);assert.equal(f.state().rollbacks,1);
  if(!rollbackFails){assert.deepEqual(f.state().data,before.data);assert.deepEqual(f.state().ids,before.ids);}
 }
 for(const change of ['locked','pixel','wrong-document','expired','cancelled','multi-copy','non-rgb']){
  const f=fixture();await f.run('shape.copyPaint');f.select([2,3]);
  if(change==='locked')f.row(2).layerLocking.protectAll=true;
  if(change==='pixel')f.row(2).hasVectorMask=false;
  if(change==='non-rgb')f.doc.mode='CMYK';
  if(change==='cancelled')f.cancel(true);
  let extra={};if(change==='wrong-document')extra.target={session:'s',document_id:99,active_layer_id:3,layer_ids:[2,3]};
  if(change==='expired')extra.expires_at_ms=0;
  await assert.rejects(f.run(change==='multi-copy'?'shape.copyPaint':'shape.pastePaint',extra));assert.equal(f.state().histories,0);assert.equal(f.state().writes,0);
 }
 const a=fixture(),b=fixture();await a.run('shape.copyPaint');assert(!b.api.available());
 const gradient={channel:'fill',color:{mode:'RGB',depth:8,profile:null},paint:{kind:'gradient',method:'classic',
  stops:[{location:0,rgb:[12,23,34],midpoint:37,source:'userStop'},{location:4096,rgb:[65,76,87],midpoint:50,source:'userStop'}],
  opacity_stops:[{location:0,opacity:42,midpoint:59},{location:4096,opacity:84,midpoint:50}],
  options:{style:'reflected',angle:38,scale:71,offset_x:3,offset_y:8,reverse:true,dither:true,align:false,smoothness:3000}}};
 for(const count of [1,3]){
  const f=fixture();f.select(Array.from({length:count},(_,i)=>i+1));
  f.row(1).adjustment=[{_obj:'solidColorLayer',color:{_obj:'RGBColor',red:3,grain:4,blue:5}}];
  if(count>1){f.row(3).hasVectorMask=false;delete f.row(3).AGMStrokeStyleInfo;}
  const before=f.state();
  const result=await f.run('gradient.pasteLayers',{gradient});
  assert.equal(result.count,count);assert.equal(f.state().histories,1);
  assert.deepEqual(f.state().ids,before.ids);assert.equal(f.state().active,before.active);
  for(const id of before.ids){
   const row=f.row(id),old=before.data[id-1][1];
   assert.equal(row.adjustment[0].type._value,'reflected');
   assert.equal(row.adjustment[0].gradient.transparency[0].opacity._value,42);
   assert.equal(row.adjustment[0].gradient.colors[0].midpoint,37);
   assert.deepEqual(row.AGMStrokeStyleInfo,old.AGMStrokeStyleInfo);
   assert.equal(row.vectorMaskFeather,old.vectorMaskFeather);
  }
 }
 const stroke=fixture();stroke.select([2,3]);
 const strokeSource={...gradient,channel:'stroke'},beforeStroke=stroke.state();
 await stroke.run('gradient.pasteLayers',{gradient:strokeSource});
 for(const id of [2,3]){
  assert.deepEqual(stroke.row(id).adjustment,beforeStroke.data[id-1][1].adjustment);
  assert.equal(stroke.row(id).AGMStrokeStyleInfo.strokeStyleContent.gradient.colors[0].midpoint,37);
  assert.equal(stroke.row(id).AGMStrokeStyleInfo.strokeStyleLineWidth._value,id);
 }
 const guarded=fixture();guarded.select([2,3]);guarded.doc.colorProfileName='Different profile';
 await assert.rejects(guarded.run('gradient.pasteLayers',{gradient}),/配置文件/);assert.equal(guarded.state().histories,0);
 guarded.doc.colorProfileName=null;guarded.row(3).hasVectorMask=false;
 await assert.rejects(guarded.run('gradient.pasteLayers',{gradient:strokeSource}),/渐变通道/);assert.equal(guarded.state().histories,0);
 const undo=fixture();undo.select([2,3]);const undoBefore=undo.state();undo.fail(2);
 await assert.rejects(undo.run('gradient.pasteLayers',{gradient}),/injected failure/);
 assert.equal(undo.state().rollbacks,1);assert.deepEqual(undo.state().data,undoBefore.data);
 assert.deepEqual(undo.state().ids,undoBefore.ids);
  const implicit=fixture();delete implicit.row(1).AGMStrokeStyleInfo;
  await implicit.run('gradient.pasteLayers',{gradient});
  assert.equal(implicit.row(1).AGMStrokeStyleInfo.strokeEnabled,false);
  const shapeDefault=fixture();delete shapeDefault.row(1).AGMStrokeStyleInfo;
  await shapeDefault.run('shape.copyPaint');
  shapeDefault.select([2,3]);
  await shapeDefault.run('shape.pastePaint');
  assert.equal(shapeDefault.row(3).AGMStrokeStyleInfo.strokeEnabled,false);
 console.log('PASS paint clipboard: native gradient/transparency/dashes, 1/2/8/128, one history, exact masks/effects/order, rollback and unknown without replay, locks/type/session/expiry/cancel fences');
}
main().catch(e=>{console.error(e);process.exit(1);});
