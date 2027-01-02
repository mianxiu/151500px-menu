// Production poll loop with a simulated slow DOM/color read. No real PS claim.
const assert=require('node:assert/strict'),fs=require('node:fs'),vm=require('node:vm');
const code=process.argv.includes('--baseline')?require('node:child_process').execFileSync('git',['show','HEAD:uxp/offline-probe/main.js'],{encoding:'utf8'}):fs.readFileSync('uxp/offline-probe/main.js','utf8');
const settle=async()=>{for(let i=0;i<30;i++)await new Promise(resolve=>setImmediate(resolve));};
async function host(version,official=false,socket=false,sdk=false){
 const files=new Map(),control={now:Date.now(),cost:0,reads:0,shapes:0,kind:'shape-fill',ids:[7],changed:false};
 let poll,release,releaseRead,releaseText,notify,navigate;
 const timers=[];
 const context=()=>{
   control.reads++;control.now+=control.cost;
   if(control.readError)throw control.readError;
   return {session:control.session,schema:1,document_id:1,layer_ids:control.ids,kind:control.kind,mask:15,quick_mask:127};
 };
 let wake=0;
 const publish=(name,value)=>{
   files.set(name,value);
   files.set('observer-wake.txt',String(++wake).padStart(16,'0'));
 };
 const folder={async getEntry(name){
   if(name==='menu-context-request.json')control.menuChecks=(control.menuChecks||0)+1;
   if(name==='menu-context-cancel.json')control.cancelChecks=(control.cancelChecks||0)+1;
   if(!files.has(name))throw Error('missing');
   return {async read(){return files.get(name);}};
 },async createFile(name){
   if(name==='menu-context-result.json')control.menuOpens=(control.menuOpens||0)+1;
   control.onOpen?.(name);
   if(name.startsWith('result-'))control.resultOpens=(control.resultOpens||0)+1;
   return {async write(raw){
     if(name==='menu-context-result.json'){
       const phase=JSON.parse(raw).menu_phase;
       if(control.failMenu===phase){control.failMenu=null;throw Error('menu write failed');}
       control.onMenuWrite?.(phase);
     }
     if(name.startsWith('result-')){
       const value=JSON.parse(raw);
       const phase=value.phase==='accepted' && value.captured_target?'bound':value.phase;
       (control.resultWrites??=[]).push(phase);
       if(control.failWrite===phase){control.failWrite=null;throw Error('write failed');}
     }
     files.set(name,raw);
   }};
 }};
 const labels={isShapeTool:()=>false,capture:async()=>{control.captures=(control.captures||0)+1;return {session:control.session,document_id:1,layer_ids:[7],active_layer_id:7};},
   setLabel:async request=>{control.writes=(control.writes||0)+1;
     if(request.capture_current){const saved=JSON.parse(files.get('result-'+request.id+'.json'));assert.equal(saved.phase,'accepted');assert.deepEqual(saved.captured_target,request.target);assert.equal(request.target.active_layer_id,7);}
     if(request.command==='collapseGroups')return {verified:true,selection_context:null,
       expanded:!!control.reopened,selected_groups:!control.reopened};
     if(request.command==='shape.preview')return control.preview;
     return {verified:true,selection_context:context()};},
   clipboardSmartCopy:async()=>{control.copies=(control.copies||0)+1;return {executed:true,verified:true,command:'copyStyle',count:1};},
   selectionContext:context,selectionContextFresh:async checkpoint=>{if(control.readBlock)await new Promise(r=>{releaseRead=r;});if(checkpoint)await checkpoint(!!control.readBlock);for(let i=0;i<(control.extraChecks||0);i++){control.beforeCheck?.(i);await checkpoint();}return context();},selectionMatches:value=>!control.changed && value.layer_ids.join(',')===control.ids.join(','),interfacePreferences:async()=>({}),
   observeTextSource:async()=>{if(control.textBlock)await new Promise(r=>{releaseText=r;});return control.textSource;},
   observeShape:async(context,force,catalog,checkpoint)=>{control.shapes++;if(control.block)await new Promise(r=>{release=r;});if(checkpoint)await checkpoint(true);control.afterShape=(control.afterShape||0)+1;if(control.shapeFail)throw Error('color unavailable');
     return {available:true,revision:'s:1'};}};
 labels.captureSelection=labels.capture;
 labels.idleMiddleSelection=async(previous,checkpoint)=>{
   control.middle=(control.middle||0)+1;
   await checkpoint(true);
   if(control.badScalar)throw Error('unsupported property');
   return {session:control.session,document_id:1,layer_ids:previous.layer_ids,kind:'pixel',mask:15,quick_mask:127};
 };
 labels.captureGroupTarget=async()=>{
   if(control.blockGroupCheck)await new Promise(resolve=>{control.releaseGroupCheck=resolve;});
   return {...await labels.capture(),layer_ids:control.ids.slice()};
 };
 labels.groupSelectionUnchanged=async previous=>{
   control.idChecks=(control.idChecks||0)+1;
   if(control.blockGroupCheck)await new Promise(resolve=>{control.releaseGroupCheck=resolve;});
   return previous.layer_ids.join(',')===control.ids.join(',');
 };
 labels.isolationID=()=>null;
 const sandbox={WebSocket:socket?class {
   constructor(url){assert.equal(url,'ws://localhost:15151/uxp-wake');control.socket=this;}
 }:undefined,console:{log(){}},module:{exports:{}},Date:class extends Date{static now(){return control.now;}},setInterval(fn,ms){if(ms===16)poll=fn;},
   setTimeout(fn,ms){timers.push([ms,fn]);},require(name){
   if(socket && name==='fs')return {async readFile(path,options){
     control.onRead?.(path.slice('plugin-data:/'.length));
     if(path.startsWith('plugin-data:/menu-context-')){
       const name=path.slice('plugin-data:/'.length);
       assert.equal(options.encoding,'utf-8');
       (control.menuPaths??=[]).push(name);
       if(control.brokenPath===name || !files.has(name))throw Error('unavailable');
       return files.get(name);
     }
     assert.equal(path,'plugin-data:/probe-request.json');
     assert.equal(options.encoding,'utf-8');
     control.fileReads=(control.fileReads||0)+1;
     if(control.pathUnavailable || !files.has('probe-request.json'))throw Error('not available');
     return files.get('probe-request.json');
   }};
   if(name==='./labels.js')return (ps,session)=>{control.session=session;return labels;};if(name==='./probe-config.js')return 'token';
   if(name==='photoshop')return {app:{documents:[],activeDocument:null},
     messaging:sdk?{addSDKMessagingListener(f){control.native=f;}}:undefined,
     core:{executeAsModal(){throw Error('unexpected modal');},...(official?{redrawDocument(){throw Error('unexpected redraw');}}:{})},
     action:{batchPlay(){throw Error('unexpected action');},addNotificationListener(events,handler){
       if(events.includes('zoomIn'))navigate=handler;else notify=handler;
     }}};
   if(name==='uxp')return {storage:{localFileSystem:{getDataFolder:async()=>folder,getPluginFolder:async()=>{throw Error('no manifest');}}},host:{version},versions:{}};
   throw Error(name);
 }};
 vm.runInNewContext(code,sandbox);await settle();
 const session=JSON.parse(files.get('probe-last.json')).session;
 const request=(id='a'.repeat(32),values={})=>publish('menu-context-request.json',JSON.stringify({id,session,token:'token',expires_at_ms:control.now+9000,...values}));
 return {files,control,poll:()=>poll(),request,release:()=>release(),releaseRead:()=>releaseRead(),releaseText:()=>releaseText(),
   result:()=>JSON.parse(files.get('menu-context-result.json')),notify:event=>notify(event,{}),navigate:event=>navigate(event),
   complete:()=>{const i=timers.findIndex(([ms])=>ms===0);assert.ok(i>=0);return timers.splice(i,1)[0][1]();},
   groupTimers:()=>timers.filter(([ms])=>ms===8).length,
   wakeGroup:()=>{const i=timers.findIndex(([ms])=>ms===8);assert.ok(i>=0);return timers.splice(i,1)[0][1]();},
   runPaintTimer:()=>{
     const timer=timers.findIndex(([ms])=>ms>0 && ms<=45);
     assert.notEqual(timer,-1,'Deferred shape checks use a bounded wake');
     return timers.splice(timer,1)[0][1]();
   }};
}

async function testMenuPublication(){
 for(const event of ['select','make','close','set','undo']){
   const x=await host('25.5.1',false,true),c=x.control;
   const cache=x.files.get('layer-context.json'),reads=c.reads;
   c.kind='pixel';
   c.onRead=name=>{
     if(name!=='probe-request.json'||c.reads===reads)return;
     c.onRead=null;
     if(event!=='set')c.ids=[21];
     x.notify(event);
   };
   x.request();await x.poll();await settle();
   assert.equal(x.result().menu_phase,'error','An invalidation in the final mailbox check must discard the first snapshot');
   assert.equal(x.result().mask,undefined);
   assert.equal(x.files.get('layer-context.json'),cache);
   x.request('b'.repeat(32));await x.poll();await settle();
   assert.deepEqual(x.result().layer_ids,c.ids);
   assert.equal(x.result().menu_phase,'completed');
 }
 for(const step of ['cache','shape','text']){
   const x=await host(),c=x.control,cache=x.files.get('layer-context.json');
   if(step==='cache')c.onOpen=name=>{if(name==='layer-context.json')x.notify('select');};
   if(step==='shape')c.block=true;
   if(step==='text'){c.kind='smart';c.textBlock=true;c.textSource='outdated';}
   x.request();const reading=x.poll();await settle();
   assert.equal(x.result().menu_phase,'basic');
   if(step==='cache'){
     assert.equal(x.files.get('layer-context.json'),cache);
     assert.equal(c.shapes,0);
   }else{
     x.notify('set');
     if(step==='shape')x.release();else x.releaseText();
   }
   await reading;
   assert.equal(x.result().menu_phase,'basic','Do not enrich a stale basic result');
   assert.equal(x.result().shape_editor.available,false);
   assert.equal(x.result().text_source_xmp,undefined);
 }
 for(const phase of ['reading','completed']){
   const x=await host();x.control.kind='pixel';x.control.failMenu=phase;
   x.request();await x.poll();
   assert.equal(x.result().menu_phase,'error');
   assert.equal(x.result().menu_request_id,'a'.repeat(32));
   assert.equal(x.control.menuOpens,2,'Only the error receipt reopens after a write failure');
   x.request('b'.repeat(32));await x.poll();
   assert.equal(x.result().menu_phase,'completed');
   assert.equal(x.control.menuOpens,3,'Never share the output entry between requests');
 }
 const x=await host('25.5.1',false,true),c=x.control;
 c.kind='pixel';x.files.set('menu-context-cancel.json','{}');
 c.onRead=name=>{c.now+=({'menu-context-request.json':2,'menu-context-cancel.json':3,'probe-request.json':4})[name];};
 c.onMenuWrite=phase=>{if(phase==='reading')c.now+=1;};
 x.request();await x.poll();
 const t=x.result().timings_ms;
 assert.deepEqual([t.checkpoint_ms,t.heartbeat_ms,t.request_ms,t.cancel_ms,t.command_ms,t.reading_ack_ms],[18,0,4,6,8,1]);
 assert.equal(c.menuOpens,1);
}

async function testGroupPriority(){
 const direct=(h,id)=>{
   const session=h.control.session;
   h.files.set('probe-request.json',JSON.stringify({token:'token',id:id.repeat(32),session,
     command:'collapseGroups',operation:'set_label',capture_current:true,capture_session:session,expires_at_ms:h.control.now+5000}));
 };
 const legacy=await host('24.0.1',false,false,true);
 const challengeId=JSON.parse(legacy.files.get('probe-last.json')).sdk_wake;
 assert.ok(challengeId>0);
 const sdkNotice=(stage,challenge=challengeId,pluginId='151500pxTextFilterReply')=>
   legacy.control.native({pluginId,message:{textFilterProbeStage:stage,textFilterProbeChallenge:challenge,pxWakeWindow:41}});
 direct(legacy,'2');
 sdkNotice(4,0);sdkNotice(5,0);await settle();
 assert.equal(legacy.control.writes,undefined);
 sdkNotice(4);sdkNotice(5,0);sdkNotice(5,undefined,'wrong');await settle();
 assert.equal(legacy.control.writes,undefined);
 sdkNotice(5);sdkNotice(5);await settle();
 assert.equal(legacy.control.writes,1);
 assert.equal(JSON.parse(legacy.files.get('result-'+'2'.repeat(32)+'.json')).timings_ms.wake,1);
 direct(legacy,'3');legacy.control.now+=65;await legacy.poll();await settle();
 assert.equal(legacy.control.writes,2);
 const connected=await host(undefined,false,true);
 const notify=data=>connected.control.socket.onmessage({data});
 direct(connected,'a');
 notify('!');notify('arbitrary');await settle();
 assert.equal(connected.control.writes,undefined,'ignore unpaired or invalid notices');
 notify('1'.repeat(32));notify('!');notify('!');await settle();
 assert.equal(connected.control.writes,1,'a notice during execution cannot replay the command');
 assert.deepEqual(connected.control.resultWrites,['accepted','bound','completed']);
 assert.equal(JSON.parse(connected.files.get('result-'+'a'.repeat(32)+'.json')).timings_ms.wake,1);
 await connected.poll();await settle();
 assert.equal(connected.groupTimers(),0,'connected loopback suppresses burst polling');
 direct(connected,'b');connected.control.now+=65;await connected.poll();await settle();
 assert.equal(connected.control.writes,2,'watchdog covers a lost signal');
 connected.control.socket.onclose();direct(connected,'c');await connected.poll();await settle();
 assert.equal(connected.control.writes,3,'disconnect resumes the ordinary cadence immediately');
 assert.ok(connected.control.fileReads>=3,'direct reads see atomic request replacements');
 connected.control.pathUnavailable=true;direct(connected,'d');await connected.poll();await settle();
 const directReads=connected.control.fileReads;
 direct(connected,'e');await connected.poll();await settle();
 assert.equal(connected.control.writes,5,'switching to the entry API preserves both new commands');
 assert.equal(connected.control.fileReads,directReads,'stop attempting an unsupported path API');
 const h=await host();direct(h,'7');await h.poll();await h.complete();
 assert.equal(h.control.resultOpens,1,'direct group uses one entry within the request');
 assert.deepEqual(h.control.resultWrites,['accepted','bound','completed']);
 for(const phase of ['accepted','bound','completed']){
   const broken=await host();
   broken.control.failWrite=phase;
   direct(broken,'4');await broken.poll();await broken.poll();await broken.poll();
   const result=broken.files.get('result-'+'4'.repeat(32)+'.json');
   assert.equal(broken.control.writes||0,phase==='completed'?1:0,'write barrier '+phase);
   if(phase==='completed'){
     assert.equal(broken.control.resultOpens,2,'only the failed final publication reopens the file');
     assert.deepEqual(broken.control.resultWrites,['accepted','bound','completed','completed']);
     assert.equal(JSON.parse(result).phase,'completed');
   }else if(phase==='bound')assert.equal(JSON.parse(result).phase,'failed');
   else assert.ok(!result);
 }
 const first=h.control.reads,original=h.files.get('layer-context.json');
 assert.equal(h.control.writes,1);
 for(let i=0;i<9;i++){h.control.now+=100;await h.poll();}
 assert.equal(h.control.captures,1,'only the command needs the full bind');
 assert.equal(h.control.idChecks,3,'unchanged IDs back off after the first check');
 assert.equal(h.control.reads,first,'unchanged idle selection did not rescan siblings');
 assert.equal(h.files.get('layer-context.json'),original,'no retimestamp of old permissions');
 h.control.ids=[12];h.control.now+=100;await h.poll();
 assert.equal(h.control.reads,first+1,'full context back at the deadline');
 h.control.ids=[15];h.control.now+=100;await h.poll();
 assert.equal(h.control.reads,first+2,'external selection change without a notification');
 h.notify('set');h.control.now+=10;await h.poll();
 assert.equal(h.control.reads,first+3,'notification bypasses the idle window');
 h.request();await h.poll();
 assert.deepEqual(h.result().layer_ids,[15],'explicit menu requests still bind independently');
 const early=await host();direct(early,'1');await early.poll();
 direct(early,'2');await early.complete();
 assert.equal(early.control.writes,2,'command already queued before completion starts runs without another tick');
 await early.poll();await early.poll();
 assert.equal(early.control.writes,2,'completed request is never replayed');
 const k=await host();direct(k,'8');await k.poll();
 k.control.readBlock=true;
 const work=k.complete();await settle();direct(k,'9');k.releaseRead();await work;
 assert.equal(k.control.writes,2,'command took over at the checkpoint, without a poll tick');
 k.control.readBlock=false;await k.poll();
 assert.equal(k.control.writes,2,'no duplicate submission');
 const t=await host();direct(t,'a');await t.poll();await t.complete();
 t.control.now+=100;t.control.blockGroupCheck=true;
 const idle=t.poll();await settle();
 direct(t,'b');await t.poll();await t.poll();
 assert.equal(t.control.writes,1,'cannot overlap a busy reader');
 t.control.blockGroupCheck=false;t.control.releaseGroupCheck();await idle;
 assert.equal(t.control.writes,2,'missed ticks coalesce into one immediate mailbox check');
 await t.poll();assert.equal(t.control.writes,2);
 const w=await host();await w.poll();assert.equal(w.groupTimers(),0,'no idle timer');
 direct(w,'c');await w.poll();await w.complete();
 await w.poll();await w.poll();assert.equal(w.groupTimers(),1);
 const before=w.control.reads;
 w.control.now+=150;await w.wakeGroup();
 assert.equal(w.control.reads,before,'extra wake does not perform idle host reads');
 await w.poll();direct(w,'d');w.control.now+=8;await w.wakeGroup();
 assert.equal(w.control.writes,2,'intervening command goes through the normal receipt path');
 await w.poll();assert.equal(w.control.writes,2);
 direct(w,'e');w.control.now+=1201;await w.wakeGroup();
 assert.equal(w.control.writes,2,'late timers do not extend a completed burst');
 w.control.reopened=true;await w.poll();assert.equal(w.control.writes,3);
 await w.poll();assert.equal(w.groupTimers(),1,'next fold after expansion');
 w.control.now+=1201;await w.wakeGroup();await w.poll();
 assert.equal(w.groupTimers(),0,'idle polls do not restart the timer');
 const o=await host();
 o.files.set('observer-wake.txt','0000000000000000');
 await o.poll();const checks=o.control.menuChecks;
 for(let i=0;i<5;i++){o.control.now+=16;await o.poll();}
 assert.equal(o.control.menuChecks,checks,'identical wake skips the three observer mailboxes');
 o.request();await o.poll();assert.equal(o.result().menu_request_id,'a'.repeat(32));
 await o.poll();
 const packet=JSON.parse(o.files.get('menu-context-request.json'));
 o.files.set('menu-context-request.json',JSON.stringify({...packet,id:'b'.repeat(32)}));
 o.control.now+=96;await o.poll();
 assert.equal(o.result().menu_request_id,'b'.repeat(32),'lost wake covered by fallback');
 const e=await host();const count=e.control.reads;
 e.notify('select');e.notify('set');await settle();
 assert.equal(e.control.reads,count+1,'coalesced selection event needs no timer tick');
 await e.poll();assert.equal(e.control.reads,count+1);
 const busy=await host();
 busy.control.ids=[1,2,3,4,5];busy.notify('select');await settle();
 const start=busy.control.reads;
 for(let i=0;i<10;i++){busy.control.now+=100;await busy.poll();}
 assert.equal(busy.control.reads-start,2,'large selections get two fallback scans per second');
 for(let i=0;i<12;i++){
   busy.control.now+=150;
   if(i%2)busy.notify('toolModalStateChanged');else busy.navigate('zoomIn');
   await busy.poll();
 }
 assert.equal(busy.control.reads-start,2,'no optional scans during continuous navigation');
 busy.request();await busy.poll();await settle();
 assert.deepEqual(busy.result().layer_ids,[1,2,3,4,5],'Caps still reads during navigation');
 const afterMenu=busy.control.reads;
 busy.control.now+=500;await busy.poll();
 assert.ok(busy.control.reads>afterMenu,'silent changes checked again after settling');
 busy.control.ids=[7];busy.notify('select');await settle();
 const after=busy.control.reads;
 for(let i=0;i<9;i++){busy.control.now+=100;await busy.poll();}
 assert.equal(busy.control.idChecks,2,'idle ID checks slow down outside a command burst');
 assert.equal(busy.control.reads,after);
}

async function testShapeGrace(){
 const show=async (h,delay=40)=>{
   h.request(undefined,{shape_not_before_ms:h.control.now+delay});
   await h.poll();await settle();
 };
 let h=await host(),at=h.control.now;
 await show(h);
 assert.equal(h.result().menu_phase,'basic');assert.equal(h.result().plugin_time_ms,at);
 assert.deepEqual(h.result().layer_ids,[7]);assert.equal(h.control.shapes,0);
 const reads=h.control.reads;
 h.control.now=at+39;await h.poll();await settle();
 assert.equal(h.control.reads,reads,'The grace period starts no optional background DOM work');
 h.control.now=at+40;await h.runPaintTimer();await settle();
 assert.equal(h.control.shapes,1);assert.equal(h.control.reads,reads);
 assert.equal(h.result().menu_phase,'completed');
 await h.poll();assert.equal(h.control.shapes,1);

 h=await host();at=h.control.now;await show(h);
 h.control.now=at+20;
 const copyId='4'.repeat(32),writeId='5'.repeat(32),session=h.control.session;
 const envelope={token:'token',session,expires_at_ms:at+9000};
 h.files.set('probe-request.json',JSON.stringify({...envelope,id:copyId,operation:'inspect',clipboard_smart_copy:{}}));
 await h.poll();await settle();
 assert.equal(h.control.copies,1);assert.equal(h.control.shapes,0);
 assert.equal(JSON.parse(h.files.get('probe-response.json')).id,copyId);
 assert.equal(h.files.has('result-'+copyId+'.json'),false);
 h.files.set('probe-request.json',JSON.stringify({...envelope,id:writeId,operation:'set_label',command:'selectAbove',
   capture_current:true,capture_session:session}));
 // The timer also dispatches a pending file write before considering paint.
 h.control.now=at+40;await h.runPaintTimer();await settle();
 assert.equal(h.control.writes,1);assert.equal(h.control.shapes,0);
 assert.equal(JSON.parse(h.files.get('result-'+writeId+'.json')).phase,'completed');
 await h.poll();await settle();
 assert.equal(h.control.shapes,1);assert.equal(h.result().menu_phase,'completed');

 for(const fault of ['closed','reopened','selection','generation','same-id-changed']){
   h=await host();at=h.control.now;await show(h);
   if(fault==='closed')
     h.files.set('menu-context-cancel.json',JSON.stringify({id:'a'.repeat(32),session:h.control.session,token:'token'}));
   if(fault==='reopened'){h.control.kind='pixel';h.request('b'.repeat(32));}
   if(fault==='selection')h.control.ids=[12];
   if(fault==='generation')h.notify('set');
   if(fault==='same-id-changed')h.request(undefined,{shape_not_before_ms:at+41});
   h.control.now=at+40;await h.runPaintTimer();await settle();
   assert.equal(h.control.shapes,0,fault);
   assert.equal(h.result().menu_request_id,(fault==='reopened'?'b':'a').repeat(32));
   assert.equal(h.result().menu_phase,fault==='reopened'?'completed':'basic');
 }

 h=await host();h.control.kind='smart';h.control.textSource='<text/>';await show(h);
 assert.equal(h.result().menu_phase,'completed','The shape grace period does not defer text');
 assert.equal(h.result().text_source_xmp,'<text/>');
 h=await host();await show(h,4000);
 assert.equal(h.result().menu_phase,'completed','Malformed delay cannot reserve the host');
 assert.equal(h.control.shapes,1);
 h=await host();h.control.cost=60;await show(h);
 assert.equal(h.result().menu_phase,'completed','Slow basic reads do not add another grace period');
 assert.equal(h.control.shapes,1);
}
async function testNativeMake(){
 for(const [changed,cost,delay] of [[true,10,100],[true,320,320],[true,1095,1000],[false,10,1000]]){
   const x=await host(),c=x.control;
   c.cost=cost;c.ids=[31];c.now+=1200;
   c.readError=Object.assign(Error('read interrupted'),{selectionChanged:changed});
   await x.poll();
   const snapshot=()=>JSON.parse(x.files.get('layer-context.json'));
   assert.equal(snapshot().kind,'unknown');assert.equal(snapshot().mask,0);
   const reads=c.reads;
   c.readError=null;c.ids=[32];c.now+=delay-1;
   await x.poll();assert.equal(c.reads,reads,'no busy loop after a failed read');
   c.now++;await x.poll();
   assert.deepEqual(snapshot().layer_ids,[32]);
   assert.equal(c.reads,reads+1);assert.equal(c.writes,undefined);
 }
 // A real notification invalidates the backoff. An active read must still
 // yield to the new selection without publishing an intermediate layer.
 const x=await host('25.5.1'),c=x.control;
 c.kind='pixel';c.ids=[31];c.cost=1095;
 c.readError=Object.assign(Error('stale'),{selectionChanged:true});
 x.notify('make');await settle();
 const snapshot=()=>JSON.parse(x.files.get('layer-context.json'));
 assert.equal(snapshot().mask,0);
 const reads=c.reads;
 c.readError=null;c.cost=0;c.readBlock=true;c.ids=[32];
 x.notify('make');await settle();
 c.ids=[33];x.notify('make');x.notify('select');
 c.readBlock=false;x.releaseRead();await settle();
 assert.equal(snapshot().mask,0);
 await x.poll();await settle();
 assert.deepEqual(snapshot().layer_ids,[33]);
 assert.equal(c.reads,reads+2);assert.equal(c.writes,undefined);
}
async function main(){
 if(!process.argv.includes('--baseline'))await testMenuPublication();
 if(!process.argv.includes('--baseline')){
   await testNativeMake();
   await testGroupPriority();
   await testShapeGrace();
   for(const variant of ['ready','menu','failed','consumed','invalid','other-host']){
     const x=await host(variant==='other-host'?'24.2.0':'24.0.1',variant==='other-host'),session=x.control.session;
     const request={id:'1'.repeat(32),session,token:'token',operation:'set_label',
       command:'shape.preview',gradient_view_v1:true,expires_at_ms:x.control.now+9000};
     x.control.preview={verified:true,cancelled:true,rollback_verified:variant!=='failed',
       preview:variant==='consumed'?{rotation_exit:{gesture:1}}:{native_rotate_ready:variant==='invalid'?0:1}};
     x.files.set('probe-request.json',JSON.stringify(request));
     await x.poll();await settle();
     assert.equal(JSON.parse(x.files.get('result-'+request.id+'.json')).phase,'completed');
     const reads=x.control.reads;
     if(variant==='ready'){
       x.control.now+=500;
       x.files.set('probe-request.json',JSON.stringify({...request,id:'2'.repeat(32),
         command:'gradient.restoreTool',navigation_tool:'rotateTool'}));
       await x.poll();await settle();
       assert.equal(x.control.reads,reads+1);
       x.control.now+=2250;await x.poll();await settle();
       assert.equal(x.control.reads,reads+1);
       x.control.now+=800;await x.poll();await settle();
       assert.ok(x.control.reads>reads+1);
     }else{
       x.control.now+=300;
       if(variant==='menu')x.request();
       await x.poll();await settle();
       if(variant==='menu')assert.equal(x.result().document_id,1);
       assert.ok(x.control.reads>reads,variant);
     }
   }
   for(const explicit of [false,true]){
     const x=await host('24.0.1'),session=x.control.session;
     const id='f'.repeat(32);
     x.files.set('probe-request.json',JSON.stringify({id,session,token:'token',
       operation:'set_label',command:'gradient.restoreTool',expires_at_ms:x.control.now+9000,
       target:{session,document_id:1,layer_ids:[7],active_layer_id:7}}));
     await x.poll();await settle();
     assert.equal(JSON.parse(x.files.get('result-'+id+'.json')).phase,'completed');
     const reads=x.control.reads;
     x.control.now+=300;
     if(explicit)x.request();
     await x.poll();await settle();
     if(explicit){
       assert.equal(x.result().document_id,1);
       assert.ok(x.control.reads>reads);
     }else{
       assert.equal(x.control.reads,reads);
       x.control.now+=1500;
       await x.poll();await settle();
       assert.ok(x.control.reads>reads);
     }
   }
 }
 // A pending Caps chord must win over an optional, potentially slow color
 // read. The capture/write handoff must not start that read between packets.
 let priority=await host();priority.request();priority.control.block=true;
 const submit=(id,operation)=>priority.files.set('probe-request.json',JSON.stringify({id,operation,token:'token',session:priority.control.session,expires_at_ms:priority.control.now+9000}));
 submit('capture-priority','capture');await priority.poll();await settle();
 assert.equal(priority.control.captures,1);assert.equal(priority.control.shapes,0);
 await priority.poll();await settle();assert.equal(priority.control.shapes,0,'Capture handoff must not start optional paint reads');
 submit('d'.repeat(32),'set_label');await priority.poll();await settle();
 assert.equal(priority.control.writes,1);assert.equal(priority.control.shapes,0);
 assert.equal(JSON.parse(priority.files.get('result-'+ 'd'.repeat(32)+'.json')).phase,'completed');
 priority.control.block=false;priority.control.now+=100;await priority.poll();await settle();
 assert.equal(priority.control.writes,1,'Duplicate write remains fenced');
 assert.equal(priority.control.shapes,1,'Idle menu must still finish without delaying freshness');
 assert.equal(priority.result().menu_phase,'completed');
 // Combined direct chord binds a real target before the existing executor;
 // never overwrite a menu-frozen target or allow another command family.
 const direct=await host();
 async function sendDirect(id,extra={}){direct.files.set('probe-request.json',JSON.stringify({id,operation:'set_label',command:'selectAbove',capture_current:true,capture_session:direct.control.session,token:'token',session:direct.control.session,expires_at_ms:direct.control.now+9000,...extra}));await direct.poll();await settle();return JSON.parse(direct.files.get('result-'+id+'.json'));}
 const combined=await sendDirect('e'.repeat(32));assert.equal(combined.phase,'completed');assert.equal(combined.captured_target.active_layer_id,7);assert.equal(direct.control.writes,1);assert.equal(direct.control.captures,1);
 await sendDirect('e'.repeat(32));assert.equal(direct.control.writes,1);
 for(const [i,extra] of [{command:'layer.new'},{target:{document_id:9}},{capture_session:'old'},{capture_current:'yes'}].entries()){
   assert.equal((await sendDirect(String(i+1).repeat(32),extra)).phase,'failed');assert.equal(direct.control.writes,1);assert.equal(direct.control.captures,1);
 }
 let h=await host();assert.equal(h.control.shapes,0,'Idle polling must not read vector metadata or preset catalogs');
 h.control.cost=2400;h.control.block=true;h.request();h.poll();await settle();
 assert.equal(h.result().menu_phase,'basic','Slow color read must not block ordinary layer capabilities');
 assert.equal(h.result().mask,15);assert.equal(h.result().timings_ms.selection_ms,2400);
 assert.equal(h.control.shapes,1);const before=h.control.reads;
 h.control.now+=3500;h.release();await settle();
 assert.equal(h.result().menu_phase,'completed');assert.equal(h.result().shape_editor.available,true);
 assert.ok(h.control.reads>before,'Slow color completion rereads eligibility instead of retimestamping old locks');
 assert.equal(h.result().plugin_time_ms,h.control.now);
 const shapes=h.control.shapes;await h.poll();await settle();assert.equal(h.control.shapes,shapes,'Completed menu ID must not be reread');
 h=await host();h.control.block=true;h.request();h.poll();await settle();h.control.changed=true;h.release();await settle();
 assert.equal(h.result().menu_phase,'basic','Changed identity must never publish paint metadata');
 h=await host();h.control.shapeFail=true;h.request();await h.poll();await settle();
 assert.equal(h.result().menu_phase,'completed');assert.equal(h.result().mask,15);assert.equal(h.result().shape_editor.available,false);
 h=await host();h.control.kind='pixel';h.request();await h.poll();await settle();
 assert.equal(h.result().menu_phase,'completed');assert.equal(h.control.shapes,0,'Ordinary layers must not read vector metadata');
 if(!process.argv.includes('--baseline')){
  for(const version of ['23.3.1','24.0.1','25.5.1','26.0.0']){
   const x=await host(version),c=x.control;
   assert.equal(c.middle,undefined,'startup always uses the full reader');
   const first=c.reads;
   c.now+=1100;await x.poll();
   if(version!=='24.0.1'){
     assert.equal(c.middle,undefined);
     assert.equal(c.reads,first+1);
     continue;
   }
   assert.equal(c.middle,1);
   assert.equal(c.reads,first);
   c.badScalar=true;c.now+=1100;await x.poll();
   assert.equal(c.reads,first+1,'unsupported scalar must immediately use DOM');
   c.now+=1100;await x.poll();
   assert.equal(c.middle,2,'do not repeat unsupported reads on every poll');
   assert.equal(c.reads,first+2);
   c.ids=[15];x.notify('select');await settle();
   assert.equal(c.reads,first+3,'changed selections always start with a full DOM read');
   c.badScalar=false;c.now+=1100;await x.poll();assert.equal(c.middle,3);
   x.request();await x.poll();
   assert.deepEqual(x.result().layer_ids,[15]);
   assert.equal(x.result().kind,'shape-fill','an explicit menu never uses the idle snapshot');
  }
  // Repeated idle discovery reopens the current path, never a previous
  // File. An API failure must see the replacement through getEntry now.
  for(const fallback of [false,true]){
   const x=await host('24.0.1',false,true),c=x.control;
   c.kind='pixel';
   x.request();await x.poll();await settle();
   const name='menu-context-request.json';
   c.menuChecks=0;c.menuPaths=[];
   if(fallback)c.brokenPath=name;
   x.request('b'.repeat(32));await x.poll();await settle();
   assert.equal(x.result().menu_request_id,'b'.repeat(32));
   assert.ok(c.menuPaths.includes(name));
   if(fallback)assert.ok(c.menuChecks>0);
   else assert.equal(c.menuChecks,0);
   x.files.delete(name);c.now+=100;await x.poll();
   x.request('c'.repeat(32));await x.poll();await settle();
   assert.equal(x.result().menu_request_id,'c'.repeat(32));
  }
  for(const fallback of [false,true])for(const change of ['none','closed','replaced','command']){
   const x=await host('24.0.1',false,true);
   const request='menu-context-request.json',cancel='menu-context-cancel.json';
   const id='a'.repeat(32),session=x.control.session;
   x.control.kind='pixel';x.control.readBlock=true;
   x.control.menuChecks=x.control.cancelChecks=0;x.control.menuPaths=[];
   if(fallback)x.control.brokenPath=request;
   x.files.set(cancel,JSON.stringify({id:'c'.repeat(32),session,token:'token'}));
   x.request(id);x.poll();await settle();
   assert.equal(x.result().menu_phase,'reading');
   if(change==='closed')x.files.set(cancel,JSON.stringify({id,session,token:'token'}));
   if(change==='replaced')x.request('b'.repeat(32));
   if(change==='command')x.files.set('probe-request.json',JSON.stringify({id:'during-read',operation:'capture',token:'token',session,expires_at_ms:x.control.now+9000}));
   x.control.readBlock=false;x.releaseRead();await settle();
   assert.equal(x.result().menu_phase,change==='none'?'completed':'reading');
   assert.equal(x.control.cancelChecks,0,'Cancellation must read the current path without re-opening a folder entry');
   assert.ok(x.control.menuPaths.filter(p=>p===cancel).length>=2);
   if(fallback){
    assert.ok(x.control.menuChecks>=3);
    assert.equal(x.control.menuPaths.filter(p=>p===request).length,1,'A failed path falls back for this read only');
   }else assert.equal(x.control.menuChecks,1,'Only the initial discovery uses the entry API');
   if(change==='none'){
    assert.ok(x.result().timings_ms.menu_path_reads>=2);
    assert.ok(x.result().timings_ms.checkpoint_ms>=0);
   }
   if(change==='replaced'){
    x.control.brokenPath=null;
    await x.poll();await settle();
    assert.equal(x.result().menu_request_id,'b'.repeat(32));
    assert.equal(x.result().menu_phase,'completed');
    assert.ok(x.control.menuPaths.filter(p=>p===request).length>=3);
   }
   if(change==='command')assert.equal(x.control.captures,1);
  }
  for(const variant of ['missing','entry','invalid','foreign','expired-replacement']){
   const x=await host('25.5.1',false,true);
   const id='f'.repeat(32),cancel='menu-context-cancel.json',request='menu-context-request.json';
   const live={id,session:x.control.session,token:'token'};
   x.control.kind='pixel';x.control.readBlock=true;x.control.menuPaths=[];
   if(variant==='entry'){
    x.control.brokenPath=cancel;
    x.files.set(cancel,JSON.stringify({...live,id:'a'.repeat(32)}));
   }
   x.request(id);x.poll();await settle();
   assert.equal(x.result().menu_phase,'reading');
   if(variant==='invalid')x.files.set(request,'{');
   else if(variant==='expired-replacement')x.request('1'.repeat(32),{expires_at_ms:x.control.now-1});
   else x.files.set(cancel,JSON.stringify(variant==='foreign'?{...live,session:'stale'}:live));
   x.control.readBlock=false;x.releaseRead();await settle();
   assert.equal(x.result().menu_phase,variant==='foreign'?'completed':'reading',variant);
   if(variant==='entry'){
    assert.equal(x.control.menuPaths.filter(p=>p===cancel).length,1);
    assert.ok(x.control.menuPaths.filter(p=>p===request).length>=2);
   }
  }
  for(const incoming of ['none','closed','command','superseded'])for(const elapsed of [0,12]){
   h=await host();h.control.kind='pixel';h.control.extraChecks=40;
   const id='a'.repeat(32);
   const close=()=>h.files.set('menu-context-cancel.json',JSON.stringify({id,session:h.control.session,token:'token'}));
   h.request(id);h.control.cancelChecks=0;
   h.control.beforeCheck=i=>{
    if(i===1){
     if(incoming==='closed')close();
     if(incoming==='superseded')h.request('b'.repeat(32));
     if(incoming==='command')h.files.set('probe-request.json',JSON.stringify({id:'capture-in-window',operation:'capture',token:'token',session:h.control.session,expires_at_ms:h.control.now+9000}));
     h.control.now+=elapsed;
    }
    if(i>1 && elapsed && incoming!=='none')assert.fail('Reached another host checkpoint after the polling window');
   };
   await h.poll();await settle();
   assert.equal(h.result().menu_phase,incoming==='none'?'completed':'reading');
   assert.ok(h.control.cancelChecks<=3,'Fast checkpoints repeatedly hit the same files');
   if(incoming==='command'){
     assert.equal(h.control.captures,1,'A yielded menu read dispatches without an extra poll');
    h.control.beforeCheck=null;h.control.now+=100;
    await h.poll();await settle();
    assert.equal(h.result().menu_phase,'completed','An open Caps menu must finish its first layer read after a command');
    assert.equal(h.result().mask,15);assert.equal(h.control.captures,1);
   }
  }
 }
 h=await host();h.request('b'.repeat(32),{token:'wrong'});await h.poll();await settle();assert.equal(h.files.has('menu-context-result.json'),false);
 h.request('c'.repeat(32),{expires_at_ms:h.control.now-1});await h.poll();await settle();assert.equal(h.files.has('menu-context-result.json'),false);
 h=await host();h.control.kind='pixel';h.control.readBlock=true;
 h.request('a'.repeat(32));h.poll();await settle();
 h.request('b'.repeat(32));h.releaseRead();await settle();
 assert.equal(h.result().menu_phase,'reading','Superseded read must not publish stale capabilities');
 assert.equal(h.result().mask,undefined);assert.equal(h.result().document_id,undefined);
 h.control.readBlock=false;await h.poll();await settle();
 assert.equal(h.result().menu_request_id,'b'.repeat(32),'A newer menu gets its own fresh read, never the previous result');
 if(!process.argv.includes('--baseline')){
  for(const closed of [false,true]){
   h=await host();h.control.kind='smart';h.control.textBlock=true;h.control.textSource='<test-metadata/>';
   h.request();h.poll();await settle();
   assert.equal(h.result().menu_phase,'basic');assert.equal(h.result().text_source_xmp,undefined);
   if(closed)h.files.set('menu-context-cancel.json',JSON.stringify({id:'a'.repeat(32),session:h.control.session,token:'token'}));
   h.releaseText();await settle();
   assert.equal(h.result().menu_phase,closed?'basic':'completed');
   assert.equal(h.result().text_source_xmp,closed?undefined:h.control.textSource);
   assert.equal(JSON.parse(h.files.get('layer-context.json')).text_source_xmp,undefined);
  }
 }
 // A queued command waits for the current host call, but skips remaining optional work.
 h=await host();h.control.block=true;h.request();h.poll();await settle();
 h.files.set('probe-request.json',JSON.stringify({id:'f'.repeat(32),operation:'set_label',command:'selectBelow',token:'token',session:h.control.session,expires_at_ms:h.control.now+9000}));
 await h.poll();assert.equal(h.control.writes,undefined,'Do not race a host read');
 h.release();await settle();assert.equal(h.control.afterShape,undefined,'Skip remaining optional calls');
  if(!process.argv.includes('--baseline'))assert.equal(h.control.writes,1,'Dispatch immediately after optional work yields');
 await h.poll();await settle();assert.equal(h.control.writes,1);assert.equal(h.result().menu_phase,'basic');
 // Acceptance expiry must not discard an already accepted large read.
 h=await host();h.control.block=true;h.request();h.poll();await settle();
 h.control.now+=11000;h.release();await settle();assert.equal(h.result().menu_phase,'completed');assert.equal(h.result().plugin_time_ms,h.control.now);
 const liveBeat=JSON.parse(h.files.get('probe-last.json'));assert.equal(liveBeat.reason,'read-progress');assert.equal(liveBeat.plugin_time_ms,h.control.now);assert.ok(liveBeat.metadata_time_ms<liveBeat.plugin_time_ms);
 h.control.now+=5000;await h.poll();await settle();const refreshedBeat=JSON.parse(h.files.get('probe-last.json'));assert.equal(refreshedBeat.reason,'heartbeat');assert.equal(refreshedBeat.read_only_work,undefined);
 h=await host();h.control.block=true;h.request();h.poll();await settle();
 h.control.now+=31000;h.release();await settle();assert.equal(h.result().menu_phase,'basic');
 // Background selection reads also yield before consuming the next DOM block.
 h=await host();h.control.now+=1000;h.control.readBlock=true;h.poll();await settle();
 h.files.set('probe-request.json',JSON.stringify({id:'8'.repeat(32),operation:'set_label',command:'selectAbove',token:'token',session:h.control.session,expires_at_ms:h.control.now+9000}));
  const earlierReads=h.control.reads;h.releaseRead();await settle();
  // Both the current HEAD baseline and the working tree dispatch on yield.
  assert.equal(h.control.writes,1);
  assert.equal(h.control.reads,earlierReads+1,'Only the command feedback reads selection');
 h.control.readBlock=false;await h.poll();await settle();assert.equal(h.control.writes,1);
 // Closed menu cancels only its read; wrong session/token cannot suppress it.
 for(const valid of [true,false]){
  h=await host();h.control.block=true;h.request();h.poll();await settle();
  h.files.set('menu-context-cancel.json',JSON.stringify({id:'a'.repeat(32),session:h.control.session,token:valid?'token':'wrong'}));
  h.release();await settle();assert.equal(h.result().menu_phase,valid?'basic':'completed');
 }
 h=await host();h.request();h.files.set('menu-context-cancel.json',JSON.stringify({id:'a'.repeat(32),session:h.control.session,token:'token'}));
 const reads=h.control.reads;await h.poll();await settle();assert.equal(h.control.reads,reads);assert.equal(h.control.shapes,0);
 // A prior-session packet is preserved without starving the new menu after restart.
 h=await host();const oldPacket=JSON.stringify({id:'7'.repeat(32),operation:'set_label',command:'selectBelow',token:'token',session:'previous-host',expires_at_ms:h.control.now-1});
 h.files.set('probe-request.json',oldPacket);h.request();await h.poll();await settle();
 assert.equal(h.result().menu_phase,'completed');assert.equal(h.control.writes,undefined);
 assert.equal(h.files.get('probe-request.json'),oldPacket);assert.equal(h.files.has('result-'+ '7'.repeat(32)+'.json'),false);
 for(const fields of [{padding:'x'.repeat(16400)},{padding:'x'.repeat(4100)},{id:'invalid-write-id'}]){
  h=await host();h.control.kind='pixel';
  const rejected=JSON.stringify({token:'token',session:h.control.session,id:'7'.repeat(32),operation:'set_label',expires_at_ms:h.control.now+9000,...fields});
  h.files.set('probe-request.json',rejected);h.request();await h.poll();await settle();
  assert.equal(h.result().menu_phase,'completed','A rejected packet must not starve a fresh Caps read');
  assert.equal(h.control.writes,undefined);assert.equal(h.files.get('probe-request.json'),rejected);
 }
 // Expired unseen mutation receives a matching failure, never a write;
 // accepted/other-session records remain untouched.
 h=await host();const expiredId='9'.repeat(32);
 const expired={id:expiredId,operation:'set_label',command:'selectBelow',token:'token',session:h.control.session,expires_at_ms:h.control.now-1};
 h.files.set('probe-request.json',JSON.stringify(expired));await h.poll();await settle();
 const rejection=JSON.parse(h.files.get('result-'+expiredId+'.json'));assert.equal(rejection.phase,'failed');assert.equal(rejection.not_executed,true);assert.equal(h.control.writes,undefined);
 h.files.set('probe-request.json',JSON.stringify({...expired,expires_at_ms:h.control.now+9000}));await h.poll();await settle();assert.equal(h.control.writes,undefined);
 for(const accepted of [true,false]){
  h=await host();h.files.set('probe-request.json',JSON.stringify({...expired,session:accepted?h.control.session:'old'}));
  if(accepted)h.files.set('result-'+expiredId+'.json','{"phase":"accepted"}');
  await h.poll();await settle();assert.equal(h.files.get('result-'+expiredId+'.json'),accepted?'{"phase":"accepted"}':undefined);assert.equal(h.control.writes,undefined);
 }
 // Non-interrupted DOM/modal read error must publish an explicit fast error receipt instead of silently stalling.
 h=await host();h.control.beforeCheck=()=>{throw Error('Modal dialog active');};h.control.extraChecks=1;
 h.request('e'.repeat(32));await h.poll();await settle();
 assert.equal(h.result().menu_request_id,'e'.repeat(32));
 assert.equal(h.result().menu_phase,'error');
 assert.match(h.result().error,/Modal dialog active/);
 console.log('PASS: slow basic/paint reads; private optional text source; fresh eligibility; identity/expiry/token fences; paint failure; fast error receipt; no idle color reads');
}
main().catch(e=>{console.error(e);process.exitCode=1;});
