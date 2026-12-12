// Run the production single-layer rollback with PS history's selection side effect.
const fs=require('node:fs'),vm=require('node:vm'),assert=require('node:assert/strict');
const source=fs.readFileSync('jsx/legacy_shape_preview.jsx','utf8');
const target=source.slice(source.indexOf('    function target()'),source.indexOf('    function order()'));
const vectorMask=source.slice(source.indexOf('    function vectorMaskChanged('),source.indexOf('    function maskClose('));
const rollback=source.slice(source.indexOf('    function restoreSingleSelection()')>=0?source.indexOf('    function restoreSingleSelection()'):source.indexOf('    function rollback('),source.indexOf('    function batchRun()'));
function fixture(){
 let active=26,document=59,style='preview';const events=[];
 const doc={id:59,get activeLayer(){return {id:active};},set activeHistoryState(v){
  assert.equal(v,'original');events.push('history');active=24;style='original';f.onHistory?.();
 }};
 const f={events,onHistory:null,onRefresh:null,setActive(v){active=v;},setDocument(v){document=v;}};
 const context={doc,request:{target:{document_id:59,active_layer_id:26}},anchor:{id:26,typename:'Document'},
  app:{get activeDocument(){return {id:document};},refresh(){events.push('refresh');f.onRefresh?.();}},
  selected:()=>[active],originalHistory:'original',originalMask:{},prepared:{raw:{vector:false}},
  restoring:false,changed:true,redraws:0,baselineRaw:'original',layerDescriptor:()=>({style}),
  raw:v=>v.style,same:(a,b)=>a===b,mask:()=>({}),maskClose:()=>true,progress(){},
  c:v=>v,s:v=>v,DialogModes:{NO:0},ActionReference:class{
   constructor(){this.parts=[];}putIdentifier(k,v){this.parts.push([k,v]);}},
  ActionDescriptor:class{constructor(){this.values={};}putReference(k,v){this.values[k]=v;}putBoolean(k,v){this.values[k]=v;}},
  executeAction(k,d){assert.equal(k,'slct');assert.deepEqual(d.values.null.parts,[['Lyr ',26],['document',59]]);
   assert.equal(d.values.MkVs,false);events.push('select');active=26;},
 };
 vm.createContext(context);vm.runInContext(vectorMask+target+rollback+'this.rollbackTest=rollback;',context);
 context.invariants=()=>{context.target();events.push('verify');return {style};};
 f.run=context.rollbackTest;f.context=context;return f;
}
if(process.argv.includes('--expect-old-failure')){
 const f=fixture();assert.throws(f.run,/Preview target changed/);assert.deepEqual(f.events,['history','refresh']);
 console.log('REPRODUCED: history rollback alone changes selection 26 -> 24; old code misreports target changed');
 process.exit(0);
}
{
 const f=fixture();f.run();assert.deepEqual(f.events,['history','select','refresh','verify']);assert.equal(f.context.redraws,1);
}
{
 const f=fixture();f.setActive(24);assert.throws(f.run,/Preview target changed/);assert.deepEqual(f.events,[]);
}
{
 const f=fixture();f.onHistory=()=>f.setDocument(60);assert.throws(f.run,/document changed/);assert.deepEqual(f.events,['history']);
}
{
 const f=fixture();f.onRefresh=()=>f.setActive(24);assert.throws(f.run,/Preview target changed/);
 assert.deepEqual(f.events,['history','select','refresh']);
}
{
 const f=fixture();f.context.executeAction=()=>{throw Error('Selection failed');};
 assert.throws(f.run,/Selection failed/);assert.deepEqual(f.events,['history']);
}
console.log('PASS single rollback: history-induced selection restored, document-qualified no-visibility select, external target change/read/write failures still reject');

{
 const f=fixture();f.context.request.gradient_overlay=true;
 f.run(true);assert.deepEqual(f.events,['history','select','verify']);
 const failed=fixture();failed.context.request.gradient_overlay=true;
 failed.run();assert.deepEqual(failed.events,['history','select','refresh','verify']);
 const stale=fixture();stale.context.request.gradient_overlay=true;stale.setActive(24);
 assert.throws(()=>stale.run(true),/Preview target changed/);assert.deepEqual(stale.events,[]);
}
{
 const request={id:'a',token:'b',session:'c',gradient_overlay:true};
 const box={request,progressFrame:4,range:(n,lo,hi)=>n>=lo && n<=hi};
 vm.runInNewContext(source.slice(source.indexOf('    function currentPacket('),source.indexOf('    function apply(p,')),box);
 const terminal={...request,lease_until_ms:Date.now()+3000,seq:5,phase:'commit'};
 for(const patch of [{id:'other'},{token:'other'},{session:'other'},{seq:4},{seq:4.1},{lease_until_ms:0},{phase:'unsupported'}]){
   box.readControl=()=>({...terminal,...patch});assert.ok(!box.deferOverlayRedraw('preview'));
 }
 box.readControl=()=>{throw Error('partial read');};assert.ok(!box.deferOverlayRedraw('preview'));
 for(const phase of ['commit','cancel']){
   box.readControl=()=>({...terminal,phase});assert.equal(box.deferOverlayRedraw('preview'),true);
 }
 assert.equal(box.deferOverlayRedraw('commit'),true);
 request.gradient_overlay=false;assert.equal(box.deferOverlayRedraw('commit'),false);
 console.log('Gradient terminal redraw gating and verified rollback passed');
}

{
 // Execute the actual paint loop with a mocked host. A newer preview arrives
 // while writing, both with a changed and an identical second sample.
 const code=source.slice(source.indexOf('    function currentPacket('),source.indexOf('    function readControl()'));
 for(const duplicate of [false,true]){
   const request={id:'a',token:'b',session:'c',gradient_overlay:true};
   const events=[],paint=value=>({fill:{value,enabled:true},stroke:{}});
   const box={request,progressFrame:1,range:(n,lo,hi)=>n>=lo && n<=hi,applied:paint(0),updates:0,redraws:0,
     readControl:()=>({...request,seq:box.progressFrame+1,phase:'preview',lease_until_ms:Date.now()+3000}),
     validate(){},target(){},layerDescriptor:()=>({}),raw:()=>1,expectedRaw:1,originalMask:null,
     originalFill:null,originalFillType:null,vectorMaskChanged:()=>false,prepared:{raw:{vector:false}},
     same:(a,b)=>JSON.stringify(a)===JSON.stringify(b),build:()=>({}),s:v=>v,c:v=>v,DialogModes:{NO:0},
     ActionDescriptor:class{putReference(){} putObject(){}},ActionReference:class{putEnumerated(){}},
     executeAction(){events.push('write');},verifyPaint(){events.push('verify');},
     app:{refresh(){events.push('refresh');}},progress(stage){if(stage==='ready')events.push('ready');}};
   vm.runInNewContext(code,box);
   box.apply(paint(1),'preview');
   assert.deepEqual(events,['write','verify']);
   box.progressFrame++;box.apply(paint(duplicate?1:2),'preview');
   assert.deepEqual(events,['write','verify',...(duplicate?[]:['write']),'refresh','verify','ready']);
   assert.equal(box.redraws,1);assert.equal(box.updates,2);
   box.progressFrame++;box.apply(paint(3),'commit');
   assert.equal(box.redraws,1);assert.equal(box.updates,3);
 }
 console.log('Gradient superseded preview, identical final sample, bounded redraw and commit passed');
}

{
 const request={id:'a',token:'b',session:'c',gradient_overlay:true};
 const packet={...request,seq:1,phase:'preview',lease_until_ms:1000};
 let text=JSON.stringify(packet),parses=0,reads=0;
 const box={request,range:(n,lo,hi)=>n>=lo && n<=hi,
   mailbox:{exists:true,length:text.length,open:()=>true,read(){reads++;return text;},close(){}},
   decode(value){parses++;return JSON.parse(value);}};
 vm.runInNewContext(source.slice(source.indexOf('    function currentPacket('),source.indexOf('    function loop()')),box);
 for(let i=0;i<25;i++)assert.ok(box.currentPacket(box.readControl(),999));
 assert.equal(reads,25);assert.equal(parses,1);
 assert.ok(!box.currentPacket(box.readControl(),1001));
 text=JSON.stringify({...packet,seq:2});
 assert.equal(box.readControl().seq,2);
 text=JSON.stringify({...packet,token:'z'});
 assert.ok(!box.currentPacket(box.readControl(),999));
 text='{';assert.throws(()=>box.readControl());assert.throws(()=>box.readControl());
 box.mailbox.exists=false;assert.equal(box.readControl(),null);
 box.mailbox.exists=true;text=JSON.stringify({...packet,seq:3,phase:'cancel'});
 assert.equal(box.readControl().phase,'cancel');
 console.log('Overlay rechecks file contents, identity and lease with one decode per unchanged packet');
}

{
 // Exercise the real mailbox loop on a virtual clock. Drag notifications
 // cannot authorize a write after expiry or suppress a terminal packet.
 const code=source.slice(source.indexOf('    function currentPacket('),source.indexOf('    var commit=false,leaseUntil'));
 function run(schedule,overlay=true) {
   let now=1000;
   const request={id:'a',token:'b',session:'c',gradient_overlay:overlay};
   const writes=[];
   const ctx={request,range:(n,lo,hi)=>n>=lo && n<=hi,lastSeq:0,leaseUntil:1500,
     applied:{fill:{options:{style:'linear'}}},
     Date:class {getTime(){return now;}},$:{sleep:n=>{if((now+=n)>5500)throw Error('unbounded wait');}}};
   vm.runInNewContext(code,ctx);
   ctx.readControl=()=>({id:'a',token:'b',session:'c',lease_until_ms:4500,phase:'preview',dragging:true,...schedule(now-1000)});
   ctx.apply=(_,phase)=>writes.push([ctx.progressFrame,phase,now-1000]);
   ctx.loop();
   return writes;
 }
 const burst=t=>t<400?{seq:1+Math.floor(t/40)}:t<550?{seq:10,dragging:false}:{seq:11,phase:'cancel'};
 assert.deepEqual(run(burst),[[10,'preview',400]]);
 assert.equal(run(burst,false).length,10);
 assert.deepEqual(run(t=>t<56?{seq:1}:{seq:2,phase:'cancel'}),[]);
 assert.deepEqual(run(t=>t<56?{seq:1}:{seq:2,phase:'commit'}),[[2,'commit',56]]);
 assert.deepEqual(run(t=>t<480?{seq:1}:{seq:2,phase:'cancel'}),[[1,'preview',360]]);
 const click={seq:1,paint:{fill:{options:{style:'radial'}}},dragging:false};
 assert.deepEqual(run(t=>t<128?click:{seq:2,phase:'cancel'}),[]);
 assert.deepEqual(run(t=>t<128?click:{seq:2,phase:'commit'}),[[2,'commit',128]]);
 assert.deepEqual(run(t=>t<208?click:{seq:2,phase:'cancel'}),[]);
 assert.deepEqual(run(t=>t<280?click:{seq:2,phase:'cancel'}),[[1,'preview',240]]);
 assert.deepEqual(run(t=>t<80?click:t<240?{...click,seq:2}:{seq:3,phase:'cancel'}),[[2,'preview',80]]);
 assert.deepEqual(run(t=>t<80?click:{seq:2,phase:'cancel'},false),[[1,'preview',0]]);
 const paused=t=>t<264?{seq:1}:t<320?{seq:2,dragging:false}:{seq:3,phase:'cancel'};
 assert.deepEqual(run(paused),[[2,'preview',264]]);
 assert.deepEqual(run(t=>t<1480?{seq:1+Math.floor(t/40)}:{seq:40,phase:'cancel'}),[[36,'preview',1400]]);
 assert.deepEqual(run(t=>t<40?{seq:1,lease_until_ms:1050}:{seq:2,token:'bad'}),[]);
 assert.throws(()=>run(t=>({seq:t<40?4:3})),/regressed/);
 console.log('Overlay bounded drag merge, release, terminal priority and lease checks passed');
}
