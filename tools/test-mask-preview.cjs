const assert=require('node:assert/strict');
const create=require('../uxp/offline-probe/labels.js');
const copy=v=>JSON.parse(JSON.stringify(v));
async function fixture(ordinary=false,gradient=false,coreRedraw=true,stripModalFields=false,legacyPreview=false,viewFault='',hostVersion,projectAngle){
 const layer={id:30,kind:'solid',parent:null,vectorMaskFeather:0,vectorMaskDensity:100};
 let siblingReads=0,catalogReads=0;
 let fitted=false,cancelled=false,maskWrites=0;
 const pan={reads:0,writes:[],x:1365.5,y:855};
 const doc={id:12,width:600,height:450,activeLayers:[layer],get layers(){siblingReads++;return [layer];},mode:'rgb',bitsPerChannel:8,resolution:72};
 if(viewFault==='ellipse-fit')Object.assign(doc,{width:1983,height:1736});
 if(viewFault.startsWith('rounded-'))Object.assign(doc,{width:601,height:449});
 if(viewFault.startsWith('large-'))Object.assign(doc,{width:2501,height:1801});
 let fill={_obj:'solidColorLayer',color:{_obj:'RGBColor',red:12,grain:34,blue:56}};
 let stroke={_obj:'strokeStyle',strokeStyleVersion:2,strokeEnabled:false,fillEnabled:true,
  strokeStyleLineWidth:{_unit:'pixelsUnit',_value:1},strokeStyleContent:{_obj:'solidColorLayer',color:{_obj:'RGBColor',red:0,grain:0,blue:0}}};
 stroke.strokeStyleLineCapType={_enum:'strokeStyleLineCapType',_value:'strokeStyleRoundCap'};
 if(gradient)fill={_obj:'gradientLayer',angle:{_unit:'angleUnit',_value:37},scale:{_unit:'percentUnit',_value:82},
  type:{_enum:'gradientType',_value:'linear'},gradient:{_obj:'gradientClassEvent',name:'Owned gradient',
   colors:[0,4096].map(location=>({_obj:'colorStop',color:{_obj:'RGBColor',red:12,grain:34,blue:56},location,midpoint:37})),
   transparency:[0,4096].map(location=>({_obj:'transferSpec',location,midpoint:29,opacity:{_unit:'percentUnit',_value:73}}))}};
 let resumeCalls=0,failCommit=false,histories=0,commits=0,rollbacks=0,sets=0,redraws=0,saved,failRollback=false,failRedraw=false,redrawBlock=null;
 const ps={constants:{LayerKind:{SOLIDFILL:'solid'},DocumentMode:{RGB:'rgb'},BitsPerChannelType:{EIGHT:8,SIXTEEN:16}},
 app:{documents:[doc],activeDocument:doc,currentTool:{id:'moveTool'}},action:{batchPlay:async (cs,options)=>{
  if(options.immediateRedraw){
    redraws++;
    if(viewFault==='fractional-angle' && cs.some(c=>c.to?._obj==='gradientLayer'))
      assert.ok(!cs.some(c=>c._target?.[0]?._property==='adjustment'),'direct gradient needs a separate read');
    if(viewFault==='ellipse-fit'){
      const pulses=cs.filter(c=>c._obj==='set' && c._target[0]._property==='zoom').map(c=>c.to.zoom._value);
      assert.equal(pulses.length,2);
      assert.equal(pulses[1],1/1.1);
      assert.notEqual(Math.ceil(doc.width*pulses[0]),Math.ceil(doc.width*pulses[1]));
    }
    if(viewFault==='combined')assert.deepEqual(cs.slice(-6).map(c=>c._target[0]._property),
      ['layerKind','hasVectorMask','adjustment','AGMStrokeStyleInfo','viewTransform','zoom']);
  }
  return cs.map(c=>{
  if(options.immediateRedraw){
   if(c._target[0]._property==='zoom' && c._obj==='set')return viewFault==='pulse'?{_obj:'error'}:{};
   if(!c._target[0]._property)assert.equal(c._obj,'set');
   if(failRedraw)return {_obj:'error',message:'redraw unavailable'};
  }
  if(c._obj==='$MxPV'){
   if(viewFault==='bridge-disk')throw Error('Filter Bridge Reply: disk error');
   assert.equal(c.pxViewLayer,30);assert.equal(c.pxViewDocument,12);
   if(c.pxViewPhase)redraws++;
   const receipt={...c,pxViewVersion:1,pxViewReceipt:c.pxViewSequence};
   if(viewFault==='missing')return {};
   if(viewFault==='old')receipt.pxViewReceipt--;
   if(viewFault==='target')receipt.pxViewLayer++;
   return receipt;
  }
  if(c._target?.[0]._property==='center'){
    if(c._obj==='get'){
      assert.equal(c._target[1]._id,12);pan.reads++;
      if(viewFault==='pan-target')doc.activeLayers=[];
      return {center:{horizontal:{_unit:viewFault==='pan-unit'?'pixelsUnit':'distanceUnit',_value:pan.x},
        vertical:{_unit:'distanceUnit',_value:pan.y}}};
    }
    assert.equal(c._obj,'set');assert.equal(c.to._obj,'center');
    assert.equal(c.to.horizontal._unit,'distanceUnit');assert.equal(c.to.vertical._unit,'distanceUnit');
    pan.x=c.to.horizontal._value;pan.y=c.to.vertical._value;pan.writes.push([pan.x,pan.y]);
    return {};
  }
  if(c._obj==='get' && c._target?.[0]._property==='tool'){
    if(viewFault==='rotate-unknown')throw Error('no options');
    return {currentToolOptions:{rotateAll:viewFault==='rotate-all'}};
  }
  if(c._obj==='select' && ['rotateTool','moveTool'].includes(c._target[0]._ref)){
    if(viewFault==='rotate-denied')return {_obj:'error'};
    ps.app.currentTool.id=c._target[0]._ref;return {};
  }
  if(c._obj==='select' && c._target[0]._value==='fitLayersOnScreen'){
    fitted=true;
    if(viewFault==='switch-in-fit')doc.activeLayers=[{...layer,id:31}];
    return {};
  }
  if(fitted && c._target?.[0]._property==='zoom')return {zoom:{_unit:'percentUnit',_value:3.91555555555556}};
  if(fitted && c._target?.[0]._property==='viewTransform')return {viewTransform:[600/(viewFault==='badFit'?1176:1175),0,0,450/881,-23,-15]};
  if(viewFault.startsWith('large-')){
    if(c._target?.[0]._property==='zoom')return {zoom:{_unit:'percentUnit',_value:viewFault==='large-wrong'?.7:2/3}};
    if(c._target?.[0]._property==='viewTransform')return {viewTransform:[5002/1668,0,0,3602/1201,44,55]};
  }
  if(viewFault==='ellipse-fit'){
    if(c._target?.[0]._property==='zoom')return {zoom:{_unit:'percentUnit',_value:1/1.1}};
    if(c._target?.[0]._property==='viewTransform')return {viewTransform:[3966/1803,0,0,3472/1579,-426.68,-148.97]};
  }
  if(viewFault.startsWith('rounded-')){
    if(c._target?.[0]._property==='zoom')return {zoom:{_unit:'percentUnit',_value:viewFault==='rounded-bad-zoom'?2.49:2.4876}};
    if(c._target?.[0]._property==='viewTransform'){
      const x=viewFault==='rounded-fraction'?1.0001:1;
      return {viewTransform:[.5380205953707365*x,-.59741561509287,.5974707949695722*x,
        viewFault==='rounded-shear'?.538:.5379709060631324,44,55]};
    }
  }
  if(c._target?.[0]._property==='zoom')return {zoom:{_unit:'percentUnit',_value:redraws && viewFault==='zoom'?2:1}};
  if(c._target?.[0]._property==='viewTransform' && viewFault==='reflected')return {viewTransform:[0,2,2,0,44,55]};
  if(c._target?.[0]._property==='viewTransform' && viewFault.startsWith('origin-')){
    const shift=viewFault==='origin-round' ? .00024 : .1;
    return {viewTransform:[0,2,-2,0,44+redraws*shift,55]};
  }
  if(c._target?.[0]._property==='viewTransform')return {viewTransform:viewFault==='resume-rotation'||viewFault==='rotate' && redraws>=3?[0,2,-2,0,44,55]:[2,0,0,2,0,redraws&&viewFault==='drift'?1:0]};
  if(c._obj==='set'){
   assert.equal(c._options.dialogOptions,'silent');
   if(c.to._obj==='layer'){
    maskWrites++;
    assert.equal(Object.keys(c.to).length,2,'Photoshop mask setter only supports one property per descriptor');
    assert.equal(c._target[0]._id,layer.id);assert.equal(c._target[1]._id,doc.id);
    if(c.to.vectorMaskFeather){assert.equal(c.to.vectorMaskFeather._unit,'pixelsUnit');layer.vectorMaskFeather=c.to.vectorMaskFeather._value;}
    if(c.to.vectorMaskDensity){assert.equal(c.to.vectorMaskDensity._unit,'percentUnit');layer.vectorMaskDensity=c.to.vectorMaskDensity._value;}
    return {};
   }
   if(viewFault==='fractional-angle' && c.to._obj==='gradientLayer'){
     assert.equal(fill._obj,'gradientLayer','direct set cannot convert a solid or pattern fill');
     assert.ok(!Number.isInteger(c.to.angle._value));
   }else if(!ordinary && c.to._obj!=='shapeStyle')throw Error('Set unavailable: vector-backed fills require shapeStyle');
   if(c.to.fillContents?.angle && fill._obj==='gradientLayer')assert.ok(Number.isInteger(c.to.fillContents.angle._value));
   assert.deepEqual(c._target,[{_ref:'contentLayer',_enum:'ordinal',_value:'targetEnum'}]);
   assert.equal(ps.app.activeDocument.id,12);assert.deepEqual(doc.activeLayers.map(l=>l.id),[30]);
   if(viewFault==='profile')doc.colorProfileName='Changed';
   if(viewFault==='locked')layer.positionLocked=true;
   sets++;if(c.to._obj!=='shapeStyle')fill=copy(c.to);else {if(c.to.fillContents)fill=copy(c.to.fillContents);if(c.to.strokeStyle)stroke=copy(c.to.strokeStyle);}return {};
  }
  switch(c._target[0]._property){
   case 'layerID':return {layerID:layer.id};
   case 'layerKind':return {layerKind:4};case 'hasVectorMask':return {hasVectorMask:!ordinary};
   case 'adjustment':
     if(viewFault==='fractional-angle' && sets)fill=Object.fromEntries(Object.entries(fill).reverse());
     if(projectAngle && sets && fill.angle){
       const observed=copy(fill);
       projectAngle(observed);
       return {adjustment:[observed]};
     }
     return {adjustment:[options.immediateRedraw && viewFault==='wrong-paint'?null:copy(fill)]};case 'AGMStrokeStyleInfo':return {AGMStrokeStyleInfo:copy(stroke)};
   case 'presetManager':catalogReads++;return {presetManager:[]};default:throw Error('Unexpected descriptor');
  }
 });}},core:{executeAsModal:async(fn,options)=>{
  assert.equal(options.interactive,options.commandName==='Menu paint preview'?true:undefined);
  try {return await fn({get isCancelled(){return cancelled;},hostControl:{
   suspendHistory:async()=>{histories++;saved={fill:copy(fill),stroke:copy(stroke),feather:layer.vectorMaskFeather,density:layer.vectorMaskDensity};return 7;},
   resumeHistory:async(id,commit)=>{resumeCalls++;assert.equal(id,7);if(commit){if(failCommit)throw Error('native commit interrupted');commits++;return;}rollbacks++;
     if(viewFault==='profile')delete doc.colorProfileName;
     if(viewFault==='locked')delete layer.positionLocked;
    if(failRollback)throw Error('rollback unavailable');
    fill=saved.fill;stroke=saved.stroke;layer.vectorMaskFeather=saved.feather;layer.vectorMaskDensity=saved.density;}
  }});} catch(error) {if(stripModalFields)throw Error(error.message);throw error;}
 }}};
 if(coreRedraw)ps.core.redrawDocument=async options=>{
  assert.deepEqual(options,{documentID:doc.id});redraws++;
  if(redrawBlock)await redrawBlock;
  if(failRedraw)throw Error('刷新 unavailable');return .01;
 };
 const rawApi=create(ps,'session',{legacyPreview,hostVersion});
 const api=rawApi;
 const target=await api.capture();
 const data=await api.observeShape(api.selectionContext(),true,null,null,viewFault==='fractional-angle');
 const paint=Object.fromEntries(['revision','fill','stroke','mask'].filter(k=>data[k]!==undefined).map(k=>[k,copy(data[k])]));
 // Backend canonicalization reorders keys; equality must compare values.
 paint.stroke={kind:paint.stroke.kind,enabled:paint.stroke.enabled,...(paint.stroke.rgb?{rgb:paint.stroke.rgb}:{stops:paint.stroke.stops}),width:paint.stroke.width};
 const request={command:'shape.preview',id:'a'.repeat(32),session:'session',token:'local-test',target,
  expires_at_ms:Date.now()+10000,paint};
 const packet=(seq,phase='preview',mask={feather:seq,density:70})=>({id:request.id,session:request.session,token:request.token,
  seq,phase,lease_until_ms:Date.now()+4000,paint:{...copy(paint),mask}});
 const state=()=>({histories,commits,rollbacks,resumeCalls,sets,redraws,siblingReads,catalogReads,mask:{feather:layer.vectorMaskFeather,density:layer.vectorMaskDensity}});
 return {pan,api,request,packet,layer,state,cancel:()=>{cancelled=true;},maskWrites:()=>maskWrites,tool:()=>ps.app.currentTool.id,fail:()=>{failRollback=true;},color:()=>fill.color,
  failCommit:()=>{failCommit=true;},switchTarget:()=>{doc.activeLayers=[{...layer,id:31}];},
  blockRedraw:()=>{let release;redrawBlock=new Promise(resolve=>{release=resolve;});return ()=>{redrawBlock=null;release();};},
  raw:()=>copy({fill,stroke}),external:()=>{fill.color.red=213;},failRedraw:()=>{failRedraw=true;}};
}
async function main(){
 let count=0;
 for(const sync of [false,true])for(const finish of ['commit','cancel']){
   const f=await fixture(false,false,!sync,false,sync,'fractional-angle','25.5.1');
   const original=f.raw(),initial=copy(f.request.paint);
   const frames=['linear','radial',null,'angle','reflected','diamond'].map((style,i)=>{
     const frame=f.packet(i+1,i===5?finish:'preview',initial.mask);
     if(style)frame.paint.fill={kind:'gradient',enabled:true,method:'perceptual',
       options:{style,angle:i===3?-0.48:73.82},
       stops:[{rgb:[238,17,17],location:983},{rgb:[255,255,255],location:4096}]};
     return frame;
   });
   const result=await f.api.setLabel({...f.request,paint:frames[0].paint,...(sync?{gradient_view_v1:true}:{})},
     {gradientView:sync,read:async()=>frames.shift()});
   assert.equal(result.verified,true);assert.equal(f.state().histories,1);
   if(finish==='cancel')assert.deepEqual(f.raw(),original);
   else {
     assert.equal(f.raw().fill.type._value,'diamond');
     assert.equal(f.raw().fill.angle._value,73.82);
     assert.deepEqual(f.raw().stroke,original.stroke);
   }
   count++;
 }
 for(const [host,fault] of [['23.3.1','commit'],['23.3.1','negative'],['23.3.1','cancel'],['24.0.1','other-host'],['23.5.0','other-host'],
        ['23.3.1','wrong-angle'],['23.3.1','wrong-color'],['23.3.1','wrong-location']]){
   const f=await fixture(false,true,false,false,true,'fractional-angle',host,desc=>{
     desc.angle._value=Math.trunc(desc.angle._value)+(fault==='wrong-angle'?1:0);
     if(fault==='wrong-color')desc.gradient.colors[0].color.red=3;
     if(fault==='wrong-location')desc.gradient.colors[0].location++;
   });
   const original=f.raw(),frames=['preview',fault==='cancel'?'cancel':'commit'].map((phase,i)=>{
     const frame=f.packet(i+1,phase,f.request.paint.mask);
     frame.paint.fill.options.angle=i?(fault==='negative'?-42.5:73.82):42.5;
     return frame;
   });
   const outcome=f.api.setLabel({...f.request,gradient_view_v1:true},{gradientView:true,read:async()=>frames.shift()});
   if(['commit','negative','cancel'].includes(fault))assert.equal((await outcome).verified,true);
   else await assert.rejects(outcome,/填充预览颜色或参数读回不符/);
   if(fault==='commit'||fault==='negative')assert.equal(f.raw().fill.angle._value,fault==='negative'?-43:74);
   else assert.deepEqual(f.raw(),original);
   count++;
 }
 // A simple Caps request can acquire detailed gradient fields on a later
 // frame. Both the in-batch and separate readbacks must honor that frame.
 for(const sync of [false,true])for(const finish of ['cancel','commit']){
   const f=await fixture(false,true,!sync,false,true,'fractional-angle'),original=f.raw();
   const frames=['preview','preview',finish].map((phase,i)=>f.packet(i+1,phase,f.request.paint.mask));
   for(const key of ['options','opacity_stops'])delete f.request.paint.fill[key];
   f.request.paint.fill.stops=f.request.paint.fill.stops.map(({rgb,location})=>({rgb,location}));
   for(const [i,frame] of frames.entries()){
     frame.paint.fill.stops[0].location=983;
     frame.paint.fill.options.angle=i===0?73:73.82;
   }
   const result=await f.api.setLabel({...f.request,...(sync?{gradient_view_v1:true}:{})},
     {gradientView:sync,read:async()=>frames.shift()});
   assert.equal(result.verified,true);
   if(finish==='cancel')assert.deepEqual(original,f.raw());
   else {
     assert.equal(f.raw().fill.angle._value,73.82);
     assert.equal(f.raw().fill.gradient.colors[0].location,983);
   }
   assert.deepEqual(f.raw().stroke,original.stroke);
   count++;
 }
 for(const finish of ['cancel','commit']){
   const f=await fixture(false,true,false,false,true,'fractional-angle'),original=f.raw();
   const frames=['preview','preview',finish].map((phase,i)=>f.packet(i+1,phase,f.request.paint.mask));
   frames[0].paint.fill.options.angle=-.34;
   frames[1].paint.fill.options.angle=89.9;
   frames[2].paint.fill.options.angle=89.9;
   const result=await f.api.setLabel({...f.request,gradient_view_v1:true},{gradientView:true,read:async()=>frames.shift()});
   assert.equal(result.verified,true);
   if(finish==='cancel')assert.deepEqual(original,f.raw());
   else assert.equal(f.raw().fill.angle._value,89.9);
   assert.deepEqual(f.raw().stroke,original.stroke);
   count++;
 }
 for(const fault of ['ellipse-fit','large-fit','large-wrong','rounded-fit','rounded-fraction','rounded-shear','rounded-bad-zoom']){
   const f=await fixture(false,true,false,false,true,fault),original=f.raw();
   const frames=['preview','preview','cancel'].map((phase,i)=>f.packet(i+1,phase,f.request.paint.mask));
   frames.forEach((p,i)=>{p.paint.fill.stops[0].rgb=[90+i,80,70];});
   const run=f.api.setLabel({...f.request,gradient_view_v1:true},{gradientView:true,read:async()=>frames.shift()});
   if(fault.endsWith('-fit'))assert.equal((await run).rollback_verified,true);
   else await assert.rejects(run,/视口/);
   assert.equal(f.state().sets,fault.endsWith('-fit')?2:0);
   assert.deepEqual(original,f.raw());count++;
 }
 for(const fault of ['combined','wrong-paint','wrong-base','cancel','profile','locked']){
   const f=await fixture(false,true,false,false,true,fault),old=f.raw(),mask=f.request.paint.mask;
   const prepare={...f.packet(1,'preview',mask),prepare_only:true};
   if(fault==='wrong-base')prepare.paint.fill.stops[0].rgb=[1,2,3];
   const edit=f.packet(2,'preview',mask);edit.paint.fill.stops[0].rgb=[110,80,90];
   const frames=[prepare,...(fault==='cancel'?[]:[edit]),f.packet(3,'cancel',mask)];
   const run=f.api.setLabel({...f.request,gradient_view_v1:true},{gradientView:true,read:async()=>frames.shift(),
     applied:async v=>{
       if(v.seq===1){
         assert.equal(v.prepared,true);assert.equal(v.updates,0);assert.equal(v.redraw_completed,false);
         assert.equal(f.state().sets,0);assert.equal(f.state().redraws,0);
       }else assert.equal(v.view_sequence,2);
     }});
   if(fault==='wrong-base')await assert.rejects(run,/preparation/);
   else if(fault==='wrong-paint')await assert.rejects(run,/readback mismatch/);
   else if(fault==='profile' || fault==='locked')await assert.rejects(run,/preview target changed/);
   else assert.equal((await run).rollback_verified,true);
   assert.equal(f.state().sets,['cancel','wrong-base'].includes(fault)?0:1);
   assert.deepEqual(old,f.raw());count++;
 }
 for(const fault of ['','rotate-unknown','rotate-all','rotate-denied','changed-tool']){
   const f=await fixture(false,true,false,false,true,fault),initial=f.raw();
   const frames=['preview','cancel'].map((phase,i)=>f.packet(i+1,phase,f.request.paint.mask));
   frames[0].paint.fill.stops[0].rgb=[90,80,70];
   frames[1].rotation_exit={gesture:42,tool:fault==='changed-tool'?'zoomTool':'moveTool'};
   const result=await f.api.setLabel({...f.request,gradient_view_v1:true},{gradientView:true,read:async()=>frames.shift()});
   assert.equal(result.rollback_verified,true);
   assert.equal(result.preview.native_rotate_ready,fault?undefined:42);
   assert.equal(f.tool(),fault?'moveTool':'rotateTool');
   assert.deepEqual(initial,f.raw());count++;
 }
 for(const fault of ['resume-rotation','reflected','origin-round','origin-drift']){
   const f=await fixture(false,true,false,false,true,fault),initial=f.raw(),views=[];
   const edits=fault==='origin-round'?12:1;
   const frames=Array.from({length:edits+1},(_,i)=>f.packet(i+1,i===edits?'cancel':'preview',f.request.paint.mask));
   frames.forEach((p,i)=>{p.paint.fill.stops[0].rgb=[90+i,80,70];});
   const run=f.api.setLabel({...f.request,gradient_view_v1:true},{gradientView:true,read:async()=>frames.shift(),
     applied:async v=>views.push(v)});
   if(fault==='reflected' || fault==='origin-drift')await assert.rejects(run);
   else {
     assert.equal((await run).rollback_verified,true);
     assert.equal(views.length,edits);
     assert.deepEqual(views.at(-1).matrix,[0,2,-2,0,fault==='origin-round'?44+edits*.00024:44,55]);
   }
   assert.deepEqual(initial,f.raw());count++;
 }
 for(const fault of ['pan','pan-unit','pan-target']){
   const f=await fixture(false,true,false,false,true,fault),original=f.raw();
   const frames=['preview','preview','preview','cancel'].map((phase,i)=>f.packet(i+1,phase,f.request.paint.mask));
   for(const [i,gesture,dx,dy] of [[0,4,21,10],[1,4,98,65],[2,5,-98,-65]])
     frames[i].navigation={serial:i+1,gesture,zoom:false,dx,dy,w:2610,h:1882,dpi:2,end:i>0};
   const run=f.api.setLabel({...f.request,gradient_view_v1:true},{gradientView:true,read:async()=>frames.shift()});
   if(fault==='pan'){
     assert.equal((await run).rollback_verified,true);
     assert.equal(f.pan.reads,2);
     assert.deepEqual(f.pan.writes,[[1355,850],[1316.5,822.5],[1365.5,855]]);
   }else{
     await assert.rejects(run);assert.equal(f.pan.reads,1);assert.deepEqual(f.pan.writes,[]);
   }
   assert.deepEqual(f.raw(),original);count++;
 }
 for(const fault of ['rotate','rotate-denied','rotate-unknown','rotate-all','cancel-held']){
   const f=await fixture(false,true,false,false,true,fault),initial=f.raw(),views=[];
   const frames=['preview','preview',fault==='cancel-held'?'cancel':'preview','preview','cancel']
     .map((phase,i)=>f.packet(i+1,phase,f.request.paint.mask));
   for(const p of frames)p.paint.fill.stops[0].rgb=[90,80,70];
   frames[3].paint.fill.stops[0].rgb=[120,120,120];
   for(const i of [1,2])frames[i].navigation={serial:i+1,rotate:true,gesture:9,dx:0,dy:0,dpi:2,zoom:false,end:i===2};
   const result=await f.api.setLabel({...f.request,gradient_view_v1:true},{gradientView:true,read:async()=>frames.shift(),
     applied:async v=>views.push(v)});
   assert.equal(views[1].rotate_ready,['rotate','cancel-held'].includes(fault)?9:undefined);
   if(fault==='rotate')assert.deepEqual(views[3].matrix,[0,2,-2,0,44,55]);
   assert.equal(f.tool(),'moveTool');assert.equal(result.rollback_verified,true);
   assert.equal(f.state().histories,1);assert.deepEqual(initial,f.raw());count++;
 }
 for(const pulse of [false,true])for(const end of ['commit','cancel']){
  const f=await fixture(false,false,false,false,true,pulse?'bridge-disk':''),original=f.raw(),views=[];
  const frames=['preview','preview',end].map((phase,i)=>f.packet(i+1,phase,{feather:2,density:50}));
  for(const packet of frames.slice(1))packet.paint.fill.rgb=[12,99,50];
  const result=await f.api.setLabel({...f.request,gradient_view_v1:true,shape_view_v1:true,gradient_view_pulse_v1:pulse},
   {gradientView:true,gradientViewPulse:pulse,read:async()=>frames.shift(),applied:async v=>views.push(v)});
  assert.equal(views.length,2);
  const method=pulse?'uxp.zoomPulse':'8li.MxPV';
  assert(views.every(v=>v.redraw_method===method && v.redraw_completed));
  if(end==='commit')assert.equal(result.preview.redraw_method,method);
  if(end==='cancel'){assert.equal(result.rollback_verified,true);assert.deepEqual(f.raw(),original);}
  else{assert.equal(result.verified,true);assert.equal(f.raw().fill.color.grain,99);}
 }
 {const f=await fixture(false,true,false,false,true,'switch-in-fit'),original=f.raw();
  const next=f.packet(1,'preview',f.request.paint.mask);
  next.paint.fill.stops[0].rgb=[90,80,70];
  next.navigation={serial:1,gesture:1,dx:0,dy:0,w:2526,h:1872,fit:true,dpi:2,end:true,zoom:false};
  await assert.rejects(f.api.setLabel({...f.request,gradient_view_v1:true},{
    gradientView:true,read:async()=>next
  }),error=>error.resultUnknown===true && /target changed/i.test(error.message));
  assert.equal(f.state().sets,0);assert.equal(f.state().redraws,0);
  assert.equal(f.state().rollbacks,1);assert.deepEqual(f.raw(),original);count++;
 }
 for(const fault of ['','old','target','missing','drift','zoom','pulse','fit','badFit']){
  const preflight=['old','target','missing'].includes(fault);
  const f=await fixture(false,true,false,false,true,fault),original=f.raw();
  const frames=[f.packet(1,'preview',f.request.paint.mask),f.packet(2,'commit',f.request.paint.mask)];
  for(const p of frames)p.paint.fill.stops[0].rgb=[90,80,70];
  if(['fit','badFit'].includes(fault))frames[0].navigation={serial:1,gesture:1,dx:0,dy:0,w:2526,h:1872,fit:true,dpi:2,end:true,zoom:false};
  const run=f.api.setLabel({...f.request,gradient_view_v1:true},{gradientView:true,read:async()=>frames.shift(),
   applied:async v=>{assert.equal(v.redraw_method,'8li.MxPV');assert.equal(v.view_sequence,2);}});
  if(fault && fault!=='fit'){
   await assert.rejects(run,/回执/);
   assert.equal(f.state().rollbacks,preflight?0:1);assert.deepEqual(f.raw(),original);
  }else{
   const result=await run;assert.equal(result.preview.redraw_method,'8li.MxPV');
   assert.equal(f.state().commits,1);
  }
  assert.equal(f.state().redraws,preflight?0:1);
  assert.equal(f.state().sets,preflight?0:1);count++;
 }
 {const f=await fixture(false,false,false,false,true),request={...f.request,command:'shape.legacy.preview'};
  const prepared=await f.api.prepareLegacyShape(request);assert.equal(prepared.before.preview_engine,'legacy-com');assert.equal(prepared.before.live_preview,true);
  assert.equal(f.state().histories,0);assert.equal(f.state().sets,0);
  f.switchTarget(); // A later user selection must not invalidate the native terminal proof.
  const result=await f.api.finishLegacyShape(request,prepared,{phase:'completed',result:{verified:true,count:1,placement_moves:0,paint:request.paint,preview:{engine:'standalone-extendscript',last_seq:2}}});
  assert.equal(result.verified,true);assert.equal(f.state().histories,0);assert.equal(f.state().sets,0);count++;}
 {const f=await fixture(false,false,false,false,true),request={...f.request,command:'shape.legacy.preview'};
  const prepared=await f.api.prepareLegacyShape(request);
  await assert.rejects(f.api.finishLegacyShape(request,prepared,{phase:'completed',result:{verified:true,count:1,placement_moves:0,paint:request.paint,preview:{engine:'forged',last_seq:2}}}),e=>e.resultUnknown===true);
  assert.equal(f.state().histories,0);count++;}
 {const f=await fixture(false,false,false,false,true),request={...f.request,command:'shape.legacy.preview'};
  const prepared=await f.api.prepareLegacyShape(request);
  await assert.rejects(f.api.finishLegacyShape(request,prepared,{phase:'failed',error:'native rollback unavailable',result_unknown:true}),e=>e.resultUnknown===true);
  assert.equal(f.state().histories,0);count++;}
 {const f=await fixture(false,false,false,false,true);f.request.paint.revision='stale';
  await assert.rejects(f.api.prepareLegacyShape(f.request),/已改变/);assert.equal(f.state().histories,0);assert.equal(f.state().sets,0);count++;}
 for(const change of ['fill','mask']) {
  const f=await fixture(false,false,false);f.request.command='shape.paint';
  if(change==='fill')f.request.paint.fill.rgb=[80,70,60];else f.request.paint.mask={feather:12.5,density:40};
  const result=await f.api.setLabel(f.request);assert.equal(result.verified,true);
  assert.equal(f.state().histories,1);assert.equal(f.state().commits,1);assert.equal(f.state().redraws,0);
  if(change==='fill')assert.equal(f.color().red,80);else assert.deepEqual(f.state().mask,{feather:12.5,density:40});
  count++;
 }

 for(const problem of ['rollback-fails','selection-changes']){
  const f=await fixture(false,false,true,true),frames=[f.packet(1),f.packet(2,'cancel')];
  if(problem==='rollback-fails')f.fail();
  await assert.rejects(f.api.setLabel(f.request,{read:async()=>frames.shift(),stage:async stage=>{
   if(problem==='selection-changes' && stage==='verify-rollback')f.switchTarget();
  }}),error=>error.resultUnknown===true,'Native error recreation must retain unknown rollback status');
  assert.equal(f.state().commits,0);assert.equal(f.state().resumeCalls,1,'Never repeat a resume with an uncertain outcome');count++;
 }
 for(const strip of [false,true]){
  const f=await fixture(false,false,true,strip),frames=[f.packet(1),f.packet(2,'commit')];f.failCommit();
  await assert.rejects(f.api.setLabel(f.request,{read:async()=>frames.shift()}),e=>e.resultUnknown===true);
  assert.equal(f.state().resumeCalls,1);assert.equal(f.state().rollbacks,0);count++;
 }

 for(const [stage,cancel] of [['write-mask',false],['write-mask',true],['write-color',true]]){
  const f=await fixture(),frames=[f.packet(1),f.packet(2,'cancel')];
  if(stage==='write-color')frames[0].paint.fill.rgb=[99,88,77];
  await assert.rejects(f.api.setLabel(f.request,{read:async()=>frames.shift(),stage:async value=>{
    if(value===stage)cancel?f.cancel():f.switchTarget();
  }}),error=>cancel?/cancelled preview/i.test(error.message):error.resultUnknown===true && /target changed/i.test(error.message));
  assert.equal(f.maskWrites(),0);assert.equal(f.state().sets,0);
  assert.equal(f.state().rollbacks,1);assert.equal(f.state().commits,0);count++;
 }
 {const f=await fixture(),p=f.packet(1);p.paint.fill.rgb=[99,88,77];
  await assert.rejects(f.api.setLabel(f.request,{read:async()=>p,stage:async value=>{
   if(value==='write-color')f.switchTarget();
  }}),/target changed/i);
  assert.equal(f.state().sets,0,'Changing selection across an await must not write to the new target');
  assert.equal(f.state().rollbacks,1);count++;
 }
 {const f=await fixture(),release=f.blockRedraw(),frames=[f.packet(1),f.packet(2,'cancel')];
  frames[0].paint.fill.rgb=[99,88,77];let ended=false,acknowledged=0,lastStage;
  const operation=f.api.setLabel(f.request,{read:async()=>frames.shift(),stage:async value=>{lastStage=value;},
   applied:async()=>{acknowledged++;}}).finally(()=>{ended=true;});
  await new Promise(resolve=>setTimeout(resolve,20));
  assert.equal(lastStage,'redraw-native');assert.equal(ended,false);assert.equal(acknowledged,0);
  assert.equal(f.state().sets,1);assert.equal(f.state().commits,0);
  release();const result=await operation;
  assert.equal(result.rollback_verified,true);assert.equal(f.state().histories,1);
  assert.equal(f.state().rollbacks,1);assert.equal(f.state().sets,1);count++;
 }
 // A long drag must not enumerate siblings or refresh the global preset
 // catalog. Target identity, ancestor locks and raw paint are still fresh.
 {const f=await fixture(),now=Date.now;let offset=0,frame=0,siblings;
  Date.now=()=>now()+offset;
  try {
   const result=await f.api.setLabel(f.request,{read:async()=>{
    const p=f.packet(++frame,frame===3?'cancel':'preview');p.paint.fill.rgb=[30+frame,70,120];return p;
   },applied:async()=>{
    if(siblings!==undefined)assert.equal(f.state().siblingReads,siblings,'Live frames must not reread sibling lists');
    siblings=f.state().siblingReads;offset=60000;
   }});
   assert.equal(result.rollback_verified,true);assert.equal(f.state().catalogReads,1,'Long transactions keep the frozen editor catalog');
   count++;
  }finally {Date.now=now;}
 }
 // Acknowledgement must follow an awaited UI flush, once per combined frame.
 for(const coreRedraw of [true,false])for(const channel of ['fill','stroke','mask','combined','unchanged']){
  const f=await fixture(false,false,coreRedraw),p=f.packet(1,'preview',{feather:0,density:100});
  if(!coreRedraw){await assert.rejects(f.api.setLabel(f.request,{read:async()=>p}),/缺少可用的画布重绘接口/);assert.equal(f.state().histories,0);assert.equal(f.state().sets,0);assert.equal(f.state().redraws,0);count++;continue;}
  if(channel==='fill'||channel==='combined')p.paint.fill.rgb=[100,80,60];
  if(channel==='stroke'||channel==='combined'){p.paint.stroke.enabled=true;p.paint.stroke.rgb=[20,40,60];}
  if(channel==='mask'||channel==='combined')p.paint.mask={feather:20,density:40};
  const frames=[p,{...copy(p),seq:2},{...copy(p),seq:3,phase:'cancel'}];let seen=0;
  await f.api.setLabel(f.request,{read:async()=>frames.shift(),applied:async v=>{
   assert.equal(f.state().redraws,channel==='unchanged'?0:1);
   assert.equal(v.redraw_completed,channel!=='unchanged' && seen===0);seen++;
   if(v.redraw_completed)assert.equal(v.redraw_method,coreRedraw?'core.redrawDocument':'legacy.app.refresh');
  }});
  assert.equal(seen,2);assert.equal(f.state().redraws,(channel==='unchanged'?0:1)+1);
  assert.equal(f.state().histories,1);assert.equal(f.state().rollbacks,1);count++;
 }
 for(const coreRedraw of [true,false]){const f=await fixture(false,false,coreRedraw),p=f.packet(1);f.failRedraw();let acknowledgements=0;
  await assert.rejects(f.api.setLabel(f.request,{read:async()=>p,applied:async()=>{acknowledgements++;}}),/刷新|实时预览/);
  assert.equal(acknowledgements,0);assert.equal(f.state().rollbacks,coreRedraw?1:0);count++;}
 {const f=await fixture(),frames=[f.packet(1),f.packet(2),f.packet(3,'commit')];
  for(const p of frames){p.paint.stroke.rgb=[81,72,63];p.paint.stroke.enabled=true;}
  frames[1].paint.fill.enabled=false;frames[2].paint.fill.enabled=false;
  const result=await f.api.setLabel(f.request,{read:async()=>frames.shift()});
  assert.equal(result.verified,true);assert.equal(f.raw().stroke.fillEnabled,false);
  assert.deepEqual(f.raw().stroke.strokeStyleContent.color,{_obj:'RGBColor',red:81,grain:72,blue:63});count++;}
 for(const ordinary of [false,true])for(const end of ['commit','cancel']){
  const f=await fixture(ordinary,true),original=f.raw(),frames=[f.packet(1),f.packet(2),f.packet(3,end)];
  for(const [i,p] of frames.entries()){
   if(ordinary)delete p.paint.mask;
   p.paint.fill.stops[0].rgb=[90+i,80,70];p.paint.fill.stops[0].location=100+i;
  }
  await f.api.setLabel(f.request,{read:async()=>frames.shift(),applied:async v=>{
   assert.equal(v.fill.kind,'gradient');const raw=f.raw();
   assert.deepEqual(raw.fill.angle,original.fill.angle);assert.deepEqual(raw.fill.scale,original.fill.scale);
   assert.deepEqual(raw.fill.gradient.transparency,original.fill.gradient.transparency);
   assert.equal(raw.fill.gradient.colors[0].midpoint,37);assert.deepEqual(raw.stroke,original.stroke);
  }});
  if(end==='cancel')assert.deepEqual(f.raw(),original);
  assert.equal(f.state().histories,1);count++;
 }
 for(const ordinary of [false,true])for(const end of ['commit','cancel'])for(const channel of ordinary?['fill']:['fill','stroke']){
  const f=await fixture(ordinary),original=f.raw(),frames=[1,50,51].map(seq=>f.packet(seq));
  for(const [i,p] of frames.entries()){
   if(ordinary)delete p.paint.mask;
   p.paint[channel].rgb=[100+i,70,190];if(channel==='stroke')p.paint.stroke.enabled=true;
  }
  frames[2].phase=end;let seen=0;
  const result=await f.api.setLabel(f.request,{read:async()=>frames.shift(),applied:async v=>{
   assert.deepEqual(v[channel].rgb,[100+seen,70,190]);assert.equal(f.state().commits,0);seen++;
  }});
  assert.equal(seen,2);assert.equal(f.state().histories,1);
  assert.equal(f.state().sets,end==='commit'?3:2);
  if(end==='cancel'){assert.equal(result.rollback_verified,true);assert.deepEqual(f.raw(),original);}
  else {assert.equal(result.verified,true);assert.equal(f.state().commits,1);}
  count++;
 }
 {const f=await fixture(),frames=[f.packet(1),f.packet(2),f.packet(3,'commit')];
  frames[0].paint.fill.rgb=[99,88,77]; // Return to original must really write back.
  await f.api.setLabel(f.request,{read:async()=>frames.shift()});
  assert.deepEqual(f.color(),{_obj:'RGBColor',red:12,grain:34,blue:56});assert.equal(f.state().sets,2);count++;}
 {const f=await fixture(),frames=[f.packet(1),f.packet(2,'commit')];
  for(const p of frames)p.paint.fill.rgb=[99,88,77];
  await f.api.setLabel(f.request,{read:async()=>frames.shift()});assert.equal(f.state().sets,1);count++;}
 {const f=await fixture(),frames=[f.packet(1),f.packet(2,'commit')];
  for(const p of frames)p.paint.fill.rgb=[99,88,77];
  await assert.rejects(f.api.setLabel(f.request,{read:async()=>frames.shift(),applied:async()=>f.external()}),/outside preview/);
  assert.equal(f.state().commits,0);assert.equal(f.state().rollbacks,1);count++;}
 {const f=await fixture(true),p=f.packet(1);delete p.paint.mask;
  p.paint.fill={kind:'gradient',enabled:true,stops:[{location:0,rgb:[0,0,0]},{location:4096,rgb:[255,255,255]}]};
  await assert.rejects(f.api.setLabel(f.request,{read:async()=>p}),/原生类型/);assert.equal(f.state().sets,0);count++;}
 for(const end of ['commit','cancel']){
  const f=await fixture(),frames=[f.packet(1),f.packet(90),f.packet(91,end,{feather:12.5,density:40})],seen=[];
  const result=await f.api.setLabel(f.request,{read:async()=>frames.shift(),applied:async v=>{
   seen.push(v.seq);assert.deepEqual(v.mask,f.state().mask);assert.equal(f.state().commits,0);
  }});
  assert.deepEqual(seen,[1,90]);assert.equal(f.state().histories,1);assert.equal(f.state().sets,0);
  if(end==='commit'){assert.equal(result.verified,true);assert.equal(f.state().commits,1);assert.deepEqual(f.state().mask,{feather:12.5,density:40});}
  else {assert.equal(result.rollback_verified,true);assert.equal(f.state().commits,0);assert.deepEqual(f.state().mask,{feather:0,density:100});}
  count++;
 }
 {const f=await fixture(),a=f.packet(1),last=f.packet(2,'commit',{feather:0,density:100});
  last.paint.fill.rgb=[99,88,77];const frames=[a,last];
  await f.api.setLabel(f.request,{read:async()=>frames.shift()});
  assert.deepEqual(f.state().mask,{feather:0,density:100});assert.equal(f.state().commits,1);
  assert.deepEqual(f.color(),{_obj:'RGBColor',red:99,grain:88,blue:77});count++;}
 for(const fault of ['zero','switch','lock','idle-expiry']){
  const f=await fixture(false,true,false,false,true,'fractional-angle'),original=f.raw();
  const p=f.packet(fault==='zero'?0:1,'preview',f.request.paint.mask);
  p.paint.fill.options.angle=71;
  let reads=0;
  const run=f.api.setLabel({...f.request,gradient_view_v1:true},{gradientView:true,read:async()=>{
   if(++reads>2)throw Error('missed stale frame');
   if(reads===2){
    if(fault==='switch')f.switchTarget();
    if(fault==='lock')f.layer.allLocked=true;
    if(fault==='idle-expiry')p.lease_until_ms=Date.now()-1;
   }
   return p;
  }});
  if(fault==='idle-expiry'){
   const result=await run;
   assert.equal(result.preview.reason,'lease-expired');
   assert.equal(result.rollback_verified,true);
   assert.deepEqual(f.raw(),original);
  }else await assert.rejects(run);
  assert.equal(reads,fault==='zero'?1:2);
  assert.equal(f.state().commits,0);
  assert.ok(f.state().rollbacks>=1);count++;
 }
 for(const problem of ['identity','session','token','revision','sequence','lease','mask','target','rollback']){
  const f=await fixture(),first=f.packet(10),bad=f.packet(11),frames=[first,bad];
  if(problem==='identity')bad.id='b'.repeat(32);
  if(problem==='session')bad.session='new-session';
  if(problem==='token')bad.token='other';
  if(problem==='revision')bad.paint.revision='stale';
  if(problem==='sequence')bad.seq=9;
  if(problem==='lease')bad.lease_until_ms=Date.now()+60000;
  if(problem==='mask')bad.paint.mask.feather=1001;
  if(problem==='rollback'){bad.phase='cancel';f.fail();}
  await assert.rejects(f.api.setLabel(f.request,{read:async()=>frames.shift(),applied:async()=>{
   if(problem==='target')f.layer.id=31;
  }}),e=>problem==='rollback'?e.resultUnknown===true:true);
  assert.equal(f.state().commits,0);assert.ok(f.state().rollbacks>=1);count++;
 }
 {const f=await fixture(),p=f.packet(1);p.lease_until_ms=Date.now()-1;
  const result=await f.api.setLabel(f.request,{read:async()=>p});assert.equal(result.cancelled,true);
  assert.equal(f.state().commits,0);assert.equal(f.state().rollbacks,1);count++;}
 {const f=await fixture();f.request.paint.revision='stale';
  await assert.rejects(f.api.setLabel(f.request,{read:async()=>f.packet(1)}));assert.equal(f.state().histories,0);count++;}
 {const f=await fixture(),clock=Date.now;let offset=0,frame=0;
  Date.now=()=>clock()+offset;
  try {
   const result=await f.api.setLabel(f.request,{read:async()=>f.packet(++frame,frame===1?'preview':'commit'),
    applied:async()=>{offset=5000;}});
   assert.equal(result.verified,true);assert.equal(f.state().commits,1);count++;
  }finally{Date.now=clock;}}
 console.log(`PASS mask preview: ${count} transaction cases; live readback, skipped obsolete values, final value, rollback, one history, identity and unknown guards`);
}
main().catch(e=>{console.error(e);process.exitCode=1;});
