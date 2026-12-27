const assert=require('node:assert/strict');
const fs=require('node:fs');
const vm=require('node:vm');
const source=process.argv.includes('--read-benchmark')?'./fixtures/read-strategies-0.3.11/main.js':'../uxp/offline-probe/main.js';
const code=fs.readFileSync(require('node:path').join(__dirname,source),'utf8');
const immediate=()=>new Promise(resolve=>setImmediate(resolve));
async function settle(){for(let i=0;i<25;i++)await immediate();}
function host(files,control) {
  let interval,pulse,notification;
  const timers=[],writes=[];
  const folder={
    async getEntry(name){if(!files.has(name))throw Error('missing');return entry(name);},
    async createFile(name){
      if(name==='layer-context.json' && control.beforeLayerWrite){
        const notify=control.beforeLayerWrite;control.beforeLayerWrite=null;notify();
      }
      if(!files.has(name))files.set(name,'');return entry(name);
    }
  };
  function entry(name){return {
    async read(){return files.get(name);},
    async write(raw){
      const data=JSON.parse(raw);
      if(name.startsWith('result-') && data.phase!=='accepted' && control.failFinal>0){control.failFinal--;throw Error('storage offline');}
      if(name.startsWith('result-') && data.phase==='accepted' && control.failAccepted){throw Error('disk full');}
      if(name==='probe-response.json' && control.failCompat>0){control.failCompat--;throw Error('compatibility file offline');}
      writes.push({name,id:data.id,phase:data.phase});files.set(name,raw);
    },
    async delete(){files.delete(name);}
  };}
  const labels={isolationID:()=>undefined,isShapeTool:()=>false,selectionContext:()=>{control.contextReads=(control.contextReads||0)+1;
    if(control.now!==undefined)control.now+=control.contextCost||0;
    return {session:JSON.parse(files.get('probe-last.json')).session,document_id:1,mask:0,
      kind:control.executed?'pixel':'none',layer_ids:control.executed?[control.layer||99]:[]};},documentTarget:()=>({document_ids:[]}),capture:async()=>({}),
    setLabel:async (request,io)=>{
      const saved=JSON.parse(files.get('result-'+request.id+'.json'));
      assert.equal(saved.phase,'accepted');control.executed++;
      if(control.block){await io.stage('write-color',2);await new Promise(resolve=>{control.release=resolve;});}
      if(control.unknown){const e=Error('rollback uncertain');e.resultUnknown=true;throw e;}
      return {count:1,verified:true,...(control.prepared?{selection_context:{session:JSON.parse(files.get('probe-last.json')).session,
        document_id:1,kind:'pixel',mask:0,layer_ids:[99]}}:{})};
    },selectionMatches:()=>!control.selectionChanged,interfacePreferences:async()=>({ui_theme:'dark',ui_font_size:'small'}),observeShape:async()=>({available:false}),
    createDocument:async()=>{control.created++;return {document_id:99};}};
  labels.selectionContextFresh=async()=>{
    const selected=labels.selectionContext();
    if(control.blockContext)await new Promise(resolve=>{control.releaseContext=resolve;});
    return selected;
  };
  const context={console:{log(){}},setInterval(fn,ms){if(ms===16)interval=fn;else if(ms===1000)pulse=fn;},
    setTimeout(fn,ms){if(ms===0){timers.push(fn);return;}return setTimeout(fn,ms);},clearTimeout,module:{exports:{}},require(name){
    if(name==='./probe-config.js')return 'secret';
    if(name==='./labels.js')return ()=>labels;
    if(name==='photoshop')return {
      app:{documents:[],...(control.actionOnly?{}:{activeDocument:null})},
      action:{batchPlay(){throw Error('Unexpected host action');},addNotificationListener(events,callback){notification=callback;}}
    };
    if(name==='uxp')return {storage:{localFileSystem:{getDataFolder:async()=>folder,getPluginFolder:async()=>{throw Error('not needed');}}},host:{version:control.host||'24.0.1'},versions:{uxp:'6.3.3'}};
    throw Error(name);
  }};
  if(control.now!==undefined)context.Date=class extends Date {static now(){return control.now;}};
  vm.runInNewContext(code,context);
  return {poll:()=>interval(),pulse:()=>pulse(),command:()=>context.module.exports.commands.probe(),writes,
    after:()=>timers.shift()?.(),timerCount:()=>timers.length,changed:()=>notification('select',{})};
}
function request(files,id='a'.repeat(32),operation='set_label') {
  files.set('probe-request.json',JSON.stringify({id,token:'secret',operation,expires_at_ms:Date.now()+5000}));
}
async function main(){
  // A native selection refresh must not delay the terminal result. Its cache
  // is separately updated with current capabilities as soon as the worker is idle.
  for(const hostVersion of ['24.2.0','24.2.1']) {
    const files=new Map(),control={executed:0,created:0,host:hostVersion,actionOnly:true,prepared:true};
    const plugin=host(files,control);await settle();const before=control.contextReads;
    request(files);await plugin.command();
    const receipt=JSON.parse(files.get('result-'+ 'a'.repeat(32)+'.json'));
    assert.equal(receipt.phase,'completed');assert.equal(control.contextReads,before);
    assert.equal(receipt.layer_context,undefined);
    assert.deepEqual(JSON.parse(files.get('probe-response.json')),receipt);
    await plugin.after();assert.equal(control.contextReads,before+1);
    assert.deepEqual(JSON.parse(files.get('layer-context.json')).layer_ids,[99]);
    assert.deepEqual(JSON.parse(files.get('result-'+ 'a'.repeat(32)+'.json')),receipt,'Deferred metadata never rewrites terminal evidence');
  }
  let files=new Map(),control={executed:0,created:0,failFinal:2};
  let plugin=host(files,control);await settle();request(files);
  const reads=control.contextReads;
  await plugin.command();assert.equal(control.executed,1);
  assert.equal(control.contextReads,reads,'A pending final write does not start background reads');
  assert.equal(plugin.timerCount(),0);
  assert.equal(JSON.parse(files.get('result-'+ 'a'.repeat(32)+'.json')).phase,'accepted');
  await plugin.command();assert.equal(control.executed,1);
  await plugin.command();assert.equal(control.executed,1);
  const receipt=JSON.parse(files.get('result-'+ 'a'.repeat(32)+'.json'));
  assert.equal(receipt.phase,'completed');assert.ok(receipt.session);assert.equal(receipt.schema,1);
  assert.equal(receipt.layer_context,undefined);
  assert.equal(control.contextReads,reads);
  await plugin.after();
  assert.deepEqual(JSON.parse(files.get('layer-context.json')).layer_ids,[99]);
  // Reload with the exact original, unexpired request still in the IPC slot.
  plugin=host(files,control);await settle();await plugin.command();assert.equal(control.executed,1);
  request(files,'b'.repeat(32),'new_document');await plugin.command();assert.equal(control.created,1);
  plugin=host(files,control);await settle();assert.equal(control.created,1);
  files=new Map();control={executed:0,created:0,failFinal:0,unknown:true};
  plugin=host(files,control);await settle();request(files);await plugin.command();
  assert.equal(control.executed,1);assert.equal(JSON.parse(files.get('result-'+ 'a'.repeat(32)+'.json')).result_unknown,true);
  plugin=host(files,control);await settle();assert.equal(control.executed,1);
  files=new Map();control={executed:0,created:0,failCompat:1};plugin=host(files,control);await settle();request(files);
  await plugin.command();assert.equal(control.executed,1);assert.equal(plugin.timerCount(),0);
  assert.equal(JSON.parse(files.get('result-'+ 'a'.repeat(32)+'.json')).phase,'completed');
  await plugin.command();assert.equal(control.executed,1);
  assert.equal(plugin.writes.filter(w=>w.name==='result-'+ 'a'.repeat(32)+'.json' && w.phase==='completed').length,1,
    'Compatibility response retry never rewrites the durable result');
  await plugin.after();
  files=new Map();control={executed:0,created:0,failFinal:0,failAccepted:true};
  plugin=host(files,control);await settle();request(files);await plugin.command();assert.equal(control.executed,0);
  files=new Map();control={executed:0,created:0,failFinal:0,now:Date.now(),contextCost:140};
  plugin=host(files,control);await settle();request(files);await plugin.command();await plugin.after();
  const completedReads=control.contextReads;
  await plugin.poll();await settle();
  assert.equal(control.contextReads,completedReads,'A slow completed snapshot must not immediately trigger another refresh');
  control.now+=141;await plugin.poll();await settle();
  assert.equal(control.contextReads,completedReads+1,'Refresh resumes after its bounded interval');
  for(const changed of [false,true]) {
    files=new Map();control={executed:0,created:0,failFinal:0,prepared:true,selectionChanged:changed};
    plugin=host(files,control);await settle();const reads=control.contextReads;
    request(files);await plugin.command();
    assert.equal(control.executed,1);
    assert.equal(control.contextReads,reads);
    const feedback=JSON.parse(files.get('result-'+ 'a'.repeat(32)+'.json')).layer_context;
    if(changed)assert.equal(feedback,undefined);else assert.deepEqual(feedback.layer_ids,[99]);
    assert.deepEqual(JSON.parse(files.get('layer-context.json')).layer_ids,[],'Inline feedback does not perform a pre-response file write');
    await plugin.after();assert.equal(control.contextReads,reads+(changed?1:0),'Reuse only current prepared metadata');
  }
  files=new Map();control={executed:0,created:0};plugin=host(files,control);await settle();
  const before=control.contextReads;
  request(files);await plugin.command();request(files,'b'.repeat(32));await plugin.after();
  assert.equal(control.contextReads,before,'A queued request takes priority over a deferred read');
  assert.equal(control.executed,1);
  control.layer=101;await plugin.command();await plugin.after();
  assert.equal(control.executed,2);assert.equal(control.contextReads,before+1);
  assert.deepEqual(JSON.parse(files.get('layer-context.json')).layer_ids,[101]);

  files=new Map();control={executed:0,created:0,prepared:true};plugin=host(files,control);await settle();
  request(files);await plugin.command();
  control.layer=102;plugin.changed();await plugin.after();
  assert.deepEqual(JSON.parse(files.get('layer-context.json')).layer_ids,[102],'A new generation never republishes the old prepared selection');

  files=new Map();control={executed:0,created:0};plugin=host(files,control);await settle();request(files);await plugin.command();
  control.blockContext=true;
  const deferred=plugin.after();await settle();
  assert.equal(JSON.parse(files.get('probe-response.json')).phase,'completed','A blocked host read begins only after both receipts');
  control.layer=103;plugin.changed();control.releaseContext();await deferred;
  assert.deepEqual(JSON.parse(files.get('layer-context.json')).layer_ids,[],'A changed generation cannot publish a late snapshot');
  control.blockContext=false;await plugin.poll();await plugin.after();
  assert.deepEqual(JSON.parse(files.get('layer-context.json')).layer_ids,[103]);

  files=new Map();control={executed:0,created:0};plugin=host(files,control);await settle();request(files);await plugin.command();
  control.beforeLayerWrite=()=>{control.layer=104;plugin.changed();};await plugin.after();
  assert.deepEqual(JSON.parse(files.get('layer-context.json')).layer_ids,[],'A late notification invalidates a snapshot before the file write');
  await plugin.poll();await plugin.after();
  assert.deepEqual(JSON.parse(files.get('layer-context.json')).layer_ids,[104]);

  files=new Map();control={executed:0,created:0};plugin=host(files,control);await settle();request(files);await plugin.command();
  const previousLease=JSON.parse(files.get('probe-last.json')),oldLayer=files.get('layer-context.json');
  files.set('probe-last.json',JSON.stringify({...previousLease,session:'replacement-session'}));
  await plugin.after();assert.equal(files.get('layer-context.json'),oldLayer,'A deferred reader cannot write over a different session');
  // A blocked host await must retain ownership and expose its last stage
  // without sending a second command, refreshing layer data, or clearing busy.
  files=new Map();control={executed:0,created:0,failFinal:0,block:true};
  plugin=host(files,control);await settle();
  const blockedReads=control.contextReads;
  request(files);const req=JSON.parse(files.get('probe-request.json'));req.command='shape.preview';
  files.set('probe-request.json',JSON.stringify(req));
  const operation=plugin.command();await settle();
  const heartbeat=files.get('probe-last.json');
  assert.equal(files.has('execution-'+req.id+'.json'),false,'Normal frames have no checkpoint I/O before the independent pulse');
  await plugin.pulse();
  const progress=JSON.parse(files.get('execution-'+req.id+'.json'));
  assert.equal(progress.id,req.id);assert.equal(progress.operation,req.operation);
  assert.equal(progress.command,'shape.preview');assert.equal(progress.stage,'write-color');
  assert.equal(progress.seq,2);assert.equal(progress.phase,'running');
  assert.equal(JSON.stringify(progress).includes('secret'),false);
  assert.equal('folder' in progress,false);
  assert.equal(files.get('probe-last.json'),heartbeat,'Execution pulse must not claim fresh Photoshop metadata');
  request(files,'b'.repeat(32));await plugin.poll();await settle();
  assert.equal(control.executed,1);assert.equal(control.contextReads,blockedReads);
  assert.equal(JSON.parse(files.get('result-'+req.id+'.json')).phase,'accepted');
  assert.equal(JSON.parse(files.get('result-'+req.id+'.json')).execution_exit,undefined,'A running modal cannot attest exit');
  control.release();await operation;assert.equal(JSON.parse(files.get('result-'+req.id+'.json')).phase,'completed');
  assert.deepEqual(JSON.parse(files.get('result-'+req.id+'.json')).execution_exit,{schema:1,engine:'uxp-modal',exited:true});
  const afterFinal=files.get('execution-'+req.id+'.json');await plugin.pulse();
  assert.equal(files.get('execution-'+req.id+'.json'),afterFinal,'Persisted final receipt releases pulse ownership');
  files=new Map();control={executed:0,created:0,unknown:true};plugin=host(files,control);await settle();
  const uncertain={id:'e'.repeat(32),token:'secret',operation:'set_label',command:'shape.preview',expires_at_ms:Date.now()+5000};
  files.set('probe-request.json',JSON.stringify(uncertain));await plugin.poll();await settle();
  const failure=JSON.parse(files.get('result-'+uncertain.id+'.json'));
  assert.equal(failure.phase,'failed');assert.equal(failure.result_unknown,true);
  assert.deepEqual(failure.execution_exit,{schema:1,engine:'uxp-modal',exited:true},'Content uncertainty remains independent of awaited execution exit');
  console.log('PASS: durable acceptance before mutation; final-write retry without replay; reload dedupe; unknown retained; new-document receipt; disk failure prevents mutation');
}
main().catch(error=>{console.error(error);process.exitCode=1;});
