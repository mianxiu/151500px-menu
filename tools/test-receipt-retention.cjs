const assert=require('node:assert/strict'),fs=require('node:fs'),vm=require('node:vm');
const code=process.argv.includes('--baseline')?require('node:child_process').execFileSync('git',['show','HEAD:uxp/offline-probe/main.js'],{encoding:'utf8'}):fs.readFileSync('uxp/offline-probe/main.js','utf8');
const body=code.slice(code.indexOf('let finalResultWritten='),code.indexOf('async function updateLayerContext('));
const files=new Map(),deleted=[],timers=[];
const prefixes=['result-','mask-preview-','mask-preview-status-','preview-progress-','execution-','legacy-prepared-','legacy-result-','legacy-exited-'];
const session='s';
const id=n=>n.toString(16).padStart(32,'0');
let now=1234,failOnce=null,blockingCommand=null;
function family(id){
  return [...prefixes.map(p=>p+id+'.json'),...['hash-request','before-hash-request','rollback-hash-request'].map(p=>'text-object-'+p+'-'+id+'.json'),
    ...['hash-response','before-hash-response','rollback-hash-response'].map(p=>'text-object-'+p+'-'+id+'.txt'),
    ...['before-current','rollback'].map(p=>'text-object-'+p+'-'+id+'.pdf')];
}
const folder={async getEntry(name){if(!files.has(name))throw Error('missing');return {
  async read(){return JSON.stringify(files.get(name));},
  async delete(){if(name===failOnce){failOnce=null;throw Error('held open');}deleted.push(name);files.delete(name);}
};}};
const ctx={console,session,Date:class extends Date {static now(){return now;}},token:'token',nativeSelection:false,menuRefreshId:'',contextGeneration:0,
  navigationOnly:()=>false,rotationHandoff:()=>false,groupBurstUntil:0,groupObservation:null,
  running:false,drainWake(){},activeExecution:null,pendingResponse:null,completedReceipts:[],labels:{isShapeTool:()=>true},
  readCommand:async()=>blockingCommand,record:async(f,n,v)=>{files.set(n,v);},setTimeout(fn,delay){assert.equal(delay,0);timers.push(fn);}};
vm.createContext(ctx);vm.runInContext(body+';this.finish=finishResponse;this.prepare=rememberCompletion;this.schedule=scheduleCompletionWork;',ctx);
async function complete(id,unknown=false){
  for(const file of family(id))files.set(file,{id});
  const result={schema:1,id,session,phase:unknown?'failed':'completed',result_unknown:unknown};
  ctx.prepare(result,{expires_at_ms:now+500});
  await ctx.finish(folder,result);
}

(async()=>{
  files.set('probe-last.json',{session});
  const unknown=id(700),previous=id(701),pending=id(702);
  await complete(unknown,true);
  for(const current of [previous,pending])for(const file of family(current))files.set(file,{id:current,phase:'accepted',session:'before'});
  for(let i=0;i<160;i++)await complete(id(i));
  assert.equal(deleted.length,0,'Terminal writes do not delete any receipt evidence');
  ctx.schedule(folder);assert.equal(timers.length,0,'Unexpired requests retain their replay fences');

  const accepted=id(2),foreign=id(3),split=id(4);
  files.set('result-'+accepted+'.json',{schema:1,id:accepted,session,phase:'accepted'});
  files.set('result-'+foreign+'.json',{schema:1,id:foreign,session:'different',phase:'completed'});
  files.set(`legacy-prepared-${split}.json`,{id:split,session,prepared:{split_groups:[{},{}]}});
  const splitFiles=['before-split','group-0','reference-1','render-1'].flatMap(stage=>[`text-object-${stage}-${split}.pdf`,
    `text-object-${stage}-hash-request-${split}.json`,`text-object-${stage}-hash-response-${split}.txt`]);
  for(const file of splitFiles)files.set(file,{id:split});

  now+=501;
  files.set('probe-last.json',{session:'replacement'});
  ctx.schedule(folder);await timers.shift()();assert.equal(deleted.length,0);
  files.set('probe-last.json',{session});

  blockingCommand={expires_at_ms:now+1000};
  ctx.schedule(folder);await timers.shift()();assert.equal(deleted.length,0);
  assert.equal(timers.length,0,'Do not reschedule a zero-delay loop against a waiting command');
  blockingCommand=null;

  failOnce=`mask-preview-status-${id(0)}.json`;
  ctx.schedule(folder);await timers.shift()();
  assert.ok(files.has(`result-${id(0)}.json`),'A pending deletion keeps the terminal replay fence');

  ctx.schedule(folder);
  for(let slices=0;timers.length;slices++){
    assert.ok(slices<100,'Bounded cleanup should eventually drain');
    const before=deleted.length;await timers.shift()();
    const batch=deleted.slice(before);
    assert.ok(batch.filter(name=>name.startsWith('result-')).length<=4,'At most four families per timer');
    for(const name of batch.filter(name=>name.startsWith('result-'))){
      const current=name.slice(7,-5);
      assert.equal(batch.slice(batch.indexOf(name)+1).some(file=>file.includes(current)),false,'Terminal receipt must be removed last');
    }
  }
  for(let i=0;i<160;i++)for(const file of family(id(i)))
    assert.equal(files.has(file),i>=96 || i===2 || i===3,file+' retention');
  for(const current of [unknown,previous,pending])for(const file of family(current))
    assert.ok(files.has(file),'preserve '+file);
  for(const file of splitFiles)assert.equal(files.has(file),false,file+' split retention');
  assert.equal(ctx.completedReceipts.length,64);
  console.log('PASS: deferred four-family cleanup, last 64, original expiry, session/active fences, and accepted/unknown/partial proof');
})().catch(e=>{console.error(e);process.exitCode=1;});
