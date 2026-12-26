const assert=require('node:assert/strict');
const fs=require('node:fs');
const vm=require('node:vm');
const {createGradientMapProbe}=require('../uxp/offline-probe/src/gradient-map-probe.js');

function fixture() {
  const session='1712345678901-static',token='synthetic';
  const binding={document_id:55,fixture_id:'f'.repeat(32),grant_id:'a'.repeat(32),history_id:28,
    layer_id:7,original_document_id:63,original_history_id:62,original_layer_id:3,source_layer_id:6};
  const request={expires_at_ms:Date.now()+5000,gradient_map_probe:binding,id:'0'.repeat(32),operation:'inspect',session,token};
  const marker={binding:{...binding},expires_at_ms:Date.now()+20000,schema:1,session};
  const layer={id:7,kind:'gradientMap'},base={id:6,kind:'normal'};
  const document={id:55,name:'wf6-rgb-ramp-'+binding.fixture_id+'.png',width:96,height:32,mode:'rgb',bitsPerChannel:8,
    layers:[layer,base],activeLayers:[layer],activeHistoryState:{id:28}};
  const original={id:63,activeLayers:[{id:3}],activeHistoryState:{id:62}};
  let read=0,calls=0,arm=marker,onRead=null;
  const folder={getEntry:async name=>{
    assert.equal(name,'gradient-map-inspect-arm.json');
    read++;
    if(!arm)throw Error('missing');
    return {read:async()=>JSON.stringify(arm)};
  }};
  const buffer=Uint8Array.from([0,3,0,0,71,99,108,115,255,128,0]);
  const alteration={_obj:'gradientMapClass',legacyContentData:buffer.buffer};
  const row={layerID:7,adjustment:[alteration]};
  const ps={app:{documents:[original,document],activeDocument:document},
    constants:{LayerKind:{GRADIENTMAP:'gradientMap'},DocumentMode:{RGB:'rgb'},BitsPerChannelType:{EIGHT:8}},
    core:{executeAsModal:()=>assert.fail('Gradient Map read must not run modally')},
    action:{batchPlay:async (commands,options)=>{
      calls++;
      assert.deepEqual(options,{});
      assert.deepEqual(commands,[{_obj:'get',_target:[{_ref:'layer',_id:7},{_ref:'document',_id:55}],
        _options:{dialogOptions:'dontDisplay'}}]);
      if(onRead)await onRead();
      return [row];
    }}};
  const probe=createGradientMapProbe(ps,'24.0.1',session,token);
  return {request,marker,document,original,ps,row,alteration,buffer,probe,folder,read:()=>probe.read(folder,request),
    setupArm:value=>arm=value,batchCalls:()=>calls,markerReads:()=>read,beforeReply:callback=>onRead=callback};
}

const originalHex='0003000047636c73000000180057004600360020005200470042002000730079006e007400680065007400690063002000700072006f00620065000000020000000000000032000016162c2c60600000000000001000000000320000f4f3d8d78a89000000000002000000000000003200ff000010000000003200ff0002100000200000050f828400000000000008000003000000000000000080008000800080000000';
const changedHex=originalHex.slice(0,144)+'dcdb'+originalHex.slice(148);
const bytes=hex=>Uint8Array.from(Buffer.from(hex,'hex')).buffer;

async function writeCases() {
  const rejectedTarget=['native-doc-drift','native-active-drift','native-selection-drift','history-after-native','expired-after-native'];
  for(const scenario of ['commit','busy-set','observer-fault','wrong-before','no-permit','seed-shift','set-unavailable',...rejectedTarget,
    'rollback-unconfirmed','commit-unconfirmed','modal-exit-unconfirmed']) {
    const f=fixture();
    const {gradient_map_probe:binding,...envelope}=f.request;
    const request={...envelope,operation:'set_label',command:'gradient.mapDiagnostic',gradient_map_write:{binding,before_hex:originalHex},
      target:{session:envelope.session,document_id:55,active_layer_id:7,layer_ids:[7]}};
    const previous=f.ps.action.batchPlay;
    f.document.historyStates=[{id:27},{id:28}];
    f.alteration.legacyContentData=bytes(scenario==='wrong-before'?changedHex:originalHex);
    let setCount=0,nativeReads=0,modalCount=0,stops=[],reachedSet,releaseSet;
    const stages=[];
    const atSet=new Promise(resolve=>{reachedSet=resolve;});
    const blocked=new Promise(resolve=>{releaseSet=resolve;});
    f.ps.core.executeAsModal=async run=>{
      modalCount++;
      const value=await run({isCancelled:false,hostControl:{
        suspendHistory:async args=>{assert.equal(args.documentID,55);return 19;},
        resumeHistory:async (id,commit)=>{
          assert.equal(id,19);stops.push(commit);
          if(commit){
            f.document.activeHistoryState={id:29};
            f.document.historyStates.push({id:29});
            if(scenario==='commit-unconfirmed')throw Error('lost commit');
          }else if(scenario!=='rollback-unconfirmed'){
            f.document.activeHistoryState={id:28};
            f.alteration.legacyContentData=bytes(originalHex);
          }
        },
      }});
      if(scenario==='modal-exit-unconfirmed')throw Error('host exited ambiguously');
      return value;
    };
    f.ps.action.batchPlay=async (commands,options)=>{
      const [command]=commands;
      if(command._obj==='get' && commands.length===3) {
        const active=(property,ref)=>({_obj:'get',_target:[{_ref:'property',_property:property},
          {_ref:ref,_enum:'ordinal',_value:'targetEnum'}],_options:{dialogOptions:'silent'}});
        assert.deepEqual(commands,[active('documentID','document'),active('targetLayersIDs','document'),active('layerID','layer')]);
        nativeReads++;
        if(scenario==='history-after-native')f.document.activeHistoryState={id:99};
        if(scenario==='expired-after-native')request.expires_at_ms=Date.now()-1;
        return [{documentID:scenario==='native-doc-drift'?77:55},
          {targetLayersIDs:scenario==='native-selection-drift'?[{_ref:'layer',_id:6},{_ref:'layer',_id:7}]:[{_ref:'layer',_id:7}]},
          {layerID:scenario==='native-active-drift'?6:7}];
      }
      if(command._obj==='get')return previous(commands,options);
      assert.equal(command._obj,'set');setCount++;
      assert.equal(nativeReads,1);
      assert.deepEqual(command._target,[{_ref:'adjustmentLayer',_enum:'ordinal',_value:'targetEnum'}]);
      assert.equal(command.to.gradient.randomSeed,84902532);
      assert.equal(command.to.gradient.colors[0].color.red,220);
      assert.deepEqual(command.to.gradient.transparency.map(entry=>entry.opacity._value),[100,100]);
      if(scenario==='busy-set'){reachedSet();await blocked;}
      if(scenario==='set-unavailable')return [{_obj:'error',message:'The command “Set” is not currently available.'}];
      const wrong=changedHex.slice(0,270)+'b9'+changedHex.slice(272);
      f.alteration.legacyContentData=bytes(['seed-shift','rollback-unconfirmed'].includes(scenario)?wrong:changedHex);
      return [{}];
    };
    const folder={getEntry:async filename=>({read:async()=>{
      if(filename==='gradient-map-write-arm.json')return JSON.stringify({...f.marker,before_hex:originalHex});
      assert.equal(filename,'gradient-map-write-'+request.id+'-permit.json');
      if(scenario==='no-permit')throw Error('missing');
      return JSON.stringify({schema:1,id:request.id,session:request.session,operation:'set_label',command:'gradient.mapDiagnostic',
        expires_at_ms:request.expires_at_ms,before_hex:originalHex,grant_id:binding.grant_id});
    }})};
    const probe=createGradientMapProbe(f.ps,'24.0.1',request.session,request.token);
    assert.equal(probe.acceptsWrite(request),true);
    assert.equal(probe.acceptsWrite({...request,operation:'inspect'}),false);
    assert.equal(probe.acceptsWrite({...request,gradient_map_write:{binding,before_hex:changedHex}}),false);
    const observe=stage=>{
      stages.push(stage);
      if(scenario==='observer-fault' && stage==='map-set-target-enum')throw Error('observer failure');
    };
    const committed=['commit','busy-set','observer-fault'].includes(scenario);
    if(committed || ['seed-shift','set-unavailable',...rejectedTarget].includes(scenario)){
      const operation=probe.write(folder,request,observe);
      if(scenario==='busy-set'){
        await Promise.race([atSet,operation.then(()=>assert.fail('Set should still be waiting'))]);
        await new Promise(resolve=>setImmediate(resolve));
        assert.equal(stages.at(-1),'map-set-target-enum');
        assert.equal(setCount,1);
        assert.deepEqual(stops,[]);
        releaseSet();
      }
      const outcome=await operation;
      assert.equal(outcome.mode,committed?'committed':'rolled-back');
      assert.equal(outcome.after_hex,committed?changedHex:originalHex);
      assert.equal(outcome.after_history,committed?29:28);
      assert.deepEqual(stages,[
        'map-arm-before-modal','map-permit-before-modal','map-target-before-modal','map-modal-requested',
        'map-modal-entered','map-read-before','map-permit-in-modal','map-arm-in-modal','map-suspend-history',
        'map-read-suspended','map-native-selection',
        ...(rejectedTarget.includes(scenario)?[]:['map-set-target-enum',...(scenario==='set-unavailable'?[]:['map-read-applied'])]),
        ...(committed?['map-commit-history','map-read-committed','map-await-modal-exit']:
          ['map-rollback-history','map-read-rollback','map-await-rollback-modal-exit']),
        'map-modal-exited',
      ]);
    }else {
      const noWrite=['wrong-before','no-permit'].includes(scenario);
      await assert.rejects(probe.write(folder,request,observe),error=>noWrite?error.notExecuted===true:error.resultUnknown===true);
      assert.equal(stages.at(-1),noWrite?'map-not-executed':'map-result-unknown');
      assert.equal(stages.includes('map-set-target-enum'),!noWrite);
    }
    assert.equal(modalCount,scenario==='no-permit'?0:1);
    assert.equal(nativeReads,['wrong-before','no-permit'].includes(scenario)?0:1);
    assert.equal(setCount,['wrong-before','no-permit',...rejectedTarget].includes(scenario)?0:1);
    assert.deepEqual(stops,['wrong-before','no-permit'].includes(scenario)?[]:
      [!['seed-shift','rollback-unconfirmed','set-unavailable',...rejectedTarget].includes(scenario)]);
  }
}

async function heartbeat(main) {
  const records=[],id='f'.repeat(32),folder={};
  let now=1000;
  const context={Date:{now:()=>now},session:'test',console,record:async (...args)=>records.push(args)};
  const helpers=main.slice(main.indexOf('let activeExecution=null,executionPulseRunning=false;'),
    main.indexOf('function boundedPreviewRead('));
  vm.runInNewContext(helpers+`
    this.start=value=>activeExecution=value;
    this.mark=markExecutionStage;
    this.pulse=executionPulse;
  `,context);
  context.start({folder,id,operation:'set_label',command:'gradient.mapDiagnostic',stage:'dispatch',stageAt:now,seq:0});
  assert.equal(context.mark('map-modal-requested',1),undefined);
  now+=5;
  context.mark('map-read-before',2);
  assert.deepEqual(records,[],'In-memory stages must not trigger a file write');
  now+=1000;
  await context.pulse();
  now+=1000;
  await context.pulse();
  assert.equal(records.length,2);
  for(const [target,path,receipt] of records){
    assert.equal(target,folder);
    assert.equal(path,'execution-'+id+'.json');
    assert.equal(receipt.id,id);
    assert.equal(receipt.stage,'map-read-before');
    assert.equal(receipt.stage_started_at_ms,1005);
    assert.equal(receipt.seq,2);
    assert.equal(receipt.phase,'running');
  }
  assert.equal(records[1][2].plugin_time_ms-records[0][2].plugin_time_ms,1000);
}

async function main() {
  let f=fixture();
  assert.equal(f.probe.accepts(f.request),true);
  for(const invalid of [{operation:'set_label'},{operation:'capture'},{token:'wrong'},{session:'old'},
    {id:'unbounded'},{stability_run:'unused'},{clipboard_smart_copy:{}},
    {gradient_map_probe:{...f.request.gradient_map_probe,source_layer_id:7}}])
    assert.equal(f.probe.accepts({...f.request,...invalid}),false);
  assert.equal(createGradientMapProbe(f.ps,'24.2.0',f.request.session,f.request.token).accepts(f.request),true);
  assert.equal(createGradientMapProbe({...f.ps,action:{}},'24.0.1',f.request.session,f.request.token).accepts(f.request),false);
  assert.equal(f.markerReads(),0);
  f.setupArm(null);
  await assert.rejects(f.read(),/not armed/);
  assert.equal(f.batchCalls(),0);
  f.setupArm(f.marker);
  const reply=await f.read();
  assert.deepEqual(reply,{target:f.request.gradient_map_probe,adjustment_count:1,descriptor:'gradientMapClass',
    descriptor_keys:['_obj','legacyContentData'],legacy_content:{type:'ArrayBuffer',state:'bytes',byte_length:11,
      hex:'0003000047636c73ff8000'}});
  await assert.rejects(f.read(),/already consumed/);
  assert.equal(f.batchCalls(),1);

  for(const change of [state=>state.document.name='unowned.png',state=>state.document.activeLayers.push({id:6}),
    state=>state.document.activeHistoryState.id++,state=>state.original.activeHistoryState.id++,
    state=>state.original.activeLayers[0].id++,state=>state.ps.app.documents.push({id:99}),
    state=>state.document.layers[1].id++,state=>state.document.activeLayers[0].kind='normal',
    state=>state.marker.binding.history_id++,state=>state.marker.expires_at_ms=Date.now()+1000,
    state=>state.request.expires_at_ms=0]) {
    f=fixture();change(f);
    await assert.rejects(f.read(),/not armed|no longer matches/);
    assert.equal(f.batchCalls(),0);
  }

  for(const change of [state=>state.document.activeHistoryState.id++,state=>state.original.activeHistoryState.id++,
    state=>state.setupArm(null),state=>state.marker.expires_at_ms--]) {
    f=fixture();f.beforeReply(()=>change(f));
    await assert.rejects(f.read(),/not armed|no longer matches|changed during read/);
    assert.equal(f.batchCalls(),1);
  }

  f=fixture();f.alteration.legacyContentData=new DataView(f.buffer.buffer,4,4);
  assert.deepEqual((await f.read()).legacy_content,{type:'DataView',state:'bytes',byte_length:4,hex:'47636c73'});
  f=fixture();f.alteration.legacyContentData={_raw:'untrusted text'};
  assert.deepEqual((await f.read()).legacy_content,{type:'object',state:'unsupported',keys:['_raw']});
  f=fixture();f.alteration.legacyContentData=new ArrayBuffer(8193);
  assert.deepEqual((await f.read()).legacy_content,{type:'ArrayBuffer',state:'length-out-of-range',byte_length:8193});
  f=fixture();delete f.alteration.legacyContentData;
  assert.deepEqual((await f.read()).legacy_content,{type:'missing',state:'unavailable'});
  f=fixture();delete f.row.adjustment;
  assert.deepEqual(await f.read(),{target:f.request.gradient_map_probe,adjustment_count:null,descriptor:'unavailable'});
  f=fixture();f.row.layerID=8;
  await assert.rejects(f.read(),/descriptor identity/);

  const main=fs.readFileSync(require.resolve('../uxp/offline-probe/main.js'),'utf8');
  assert.match(main,/if\(command\.gradient_map_probe!==undefined && !mapProbe\(\)\.accepts\(command\)\)return null/);
  assert.match(main,/else if\(request\.operation==='inspect'&&request\.gradient_map_probe!==undefined\)\s*response\.gradient_map_probe=await mapProbe\(\)\.read\(folder,request\)/);
  await writeCases();
  assert.match(main,/request\.operation==='set_label' && request\.command===mapWriteCommand\)\{\s*response\.result=await mapProbe\(\)\.write\(folder,request,stage=>\{/);
  await heartbeat(main);
  console.log('Gradient Map read-only envelope, opt-in grant, isolated identity, native get and RAWTYPE telemetry verified offline');
  console.log('Gradient Map native selection fence, single ordinal Set, fixed-ID readback, rollback and unknown receipts verified offline');
}

main().catch(error=>{console.error(error);process.exitCode=1;});
