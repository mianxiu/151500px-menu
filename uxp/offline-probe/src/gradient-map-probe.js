// Local diagnostic for a fresh, independently created WF6 raster fixture.
const {nativeSelectionProperty}=require('./layer-context.js');
const armFile='gradient-map-inspect-arm.json';
const writeArmFile='gradient-map-write-arm.json';
const writeCommand='gradient.mapDiagnostic';
const armLifetime=30000;
const maxBytes=8192;
const idPattern=/^[0-9a-f]{32}$/;
const bindingKeys='document_id,fixture_id,grant_id,history_id,layer_id,original_document_id,original_history_id,original_layer_id,source_layer_id';
// Fresh classical RGB/8 fixture captured independently by legacy COM and installed UXP.
const fixtureWithoutSeed='0003000047636c73000000180057004600360020005200470042002000730079006e007400680065007400690063002000700072006f00620065000000020000000000000032000016162c2c60600000000000001000000000320000f4f3d8d78a89000000000002000000000000003200ff000010000000003200ff00021000002000000000000000000000000008000003000000000000000080008000800080000000';

function keys(value) {
  return value && typeof value==='object' && !Array.isArray(value)?Object.keys(value).sort().join(','):'';
}

function validBinding(binding) {
  return keys(binding)===bindingKeys && typeof binding.grant_id==='string' && idPattern.test(binding.grant_id) &&
    typeof binding.fixture_id==='string' && idPattern.test(binding.fixture_id) &&
    ['document_id','history_id','layer_id','original_document_id','original_history_id','original_layer_id','source_layer_id']
      .every(key=>Number.isSafeInteger(binding[key]) && binding[key]>0) && binding.document_id!==binding.original_document_id &&
    binding.layer_id!==binding.source_layer_id;
}

function changePlan(hex) {
  if(typeof hex!=='string' || !/^[0-9a-f]{328}$/.test(hex) || hex.slice(0,264)+'00000000'+hex.slice(272)!==fixtureWithoutSeed)
    throw Error('Gradient Map diagnostic requires the proven classical RGB fixture');
  const seed=parseInt(hex.slice(264,272),16);
  if(seed<1 || seed>0x7fffffff)throw Error('Gradient Map diagnostic seed is outside the tested signed range');
  return {seed,after:hex.slice(0,144)+'dcdb'+hex.slice(148)};
}

function structuredSet(seed) {
  const color=(location,red,grain,blue)=>({_obj:'colorStop',location,midpoint:50,
    type:{_enum:'colorStopType',_value:'userStop'},color:{_obj:'RGBColor',red,grain,blue}});
  const opacity=location=>({_obj:'transferSpec',location,midpoint:50,opacity:{_unit:'percentUnit',_value:100}});
  return {_obj:'set',_target:[{_ref:'adjustmentLayer',_enum:'ordinal',_value:'targetEnum'}],
    to:{_obj:'gradientMapClass',reverse:false,dither:false,gradient:{_obj:'gradientClassEvent',
      name:'WF6 RGB synthetic probe',gradientForm:{_enum:'gradientForm',_value:'customStops'},
      randomSeed:seed,interfaceIconFrameDimmed:4096,colors:[color(0,220,44,96),color(4096,244,216,138)],
      transparency:[opacity(0),opacity(4096)]}},_options:{dialogOptions:'dontDisplay'}};
}

function keyNames(value) {
  if(!value || typeof value!=='object' || Array.isArray(value))return [];
  return Object.keys(value).filter(key=>/^[A-Za-z_][A-Za-z0-9_]{0,39}$/.test(key)).sort().slice(0,24);
}

function rawBytes(value) {
  if(value===undefined)return {type:'missing',state:'unavailable'};
  if(value===null)return {type:'null',state:'unavailable'};
  const tag=Object.prototype.toString.call(value).slice(8,-1);
  let view;
  if(tag==='ArrayBuffer' && Number.isSafeInteger(value.byteLength)) {
    if(value.byteLength===0 || value.byteLength>maxBytes)return {type:tag,state:'length-out-of-range',byte_length:value.byteLength};
    view=new Uint8Array(value);
  }else if(typeof ArrayBuffer.isView==='function' && ArrayBuffer.isView(value)) {
    if(value.byteLength===0 || value.byteLength>maxBytes)return {type:tag,state:'length-out-of-range',byte_length:value.byteLength};
    view=new Uint8Array(value.buffer,value.byteOffset,value.byteLength);
  }else {
    // Do not infer a binary encoding from arbitrary strings or wrappers.
    return {type:Array.isArray(value)?'array':typeof value,state:'unsupported',keys:keyNames(value)};
  }
  if(view.byteLength!==value.byteLength)return {type:tag,state:'unavailable'};
  let hex='';
  for(const byte of view)hex+=byte.toString(16).padStart(2,'0');
  return {type:tag,state:'bytes',byte_length:view.byteLength,hex};
}

function createGradientMapProbe(ps,hostVersion,session,token) {
  const grants=new Set();
  function accepts(request) {
    return typeof ps.action?.batchPlay==='function' && keys(request)==='expires_at_ms,gradient_map_probe,id,operation,session,token' &&
      request.operation==='inspect' && request.session===session && request.token===token &&
      typeof request.id==='string' && idPattern.test(request.id) && Number.isSafeInteger(request.expires_at_ms) &&
      validBinding(request.gradient_map_probe);
  }
  function acceptsWrite(request) {
    const value=request?.gradient_map_write,target=request?.target;
    if(!(typeof ps.action?.batchPlay==='function' && keys(request)==='command,expires_at_ms,gradient_map_write,id,operation,session,target,token' &&
      request.command===writeCommand && request.operation==='set_label' && request.session===session && request.token===token &&
      typeof request.id==='string' && idPattern.test(request.id) && Number.isSafeInteger(request.expires_at_ms) &&
      keys(value)==='before_hex,binding' && validBinding(value.binding) &&
      keys(target)==='active_layer_id,document_id,layer_ids,session' && target.session===session &&
      target.document_id===value.binding.document_id && target.active_layer_id===value.binding.layer_id &&
      Array.isArray(target.layer_ids) && target.layer_ids.length===1 && target.layer_ids[0]===value.binding.layer_id))return false;
    try{changePlan(value.before_hex);return true;}catch(_){return false;}
  }
  async function arm(folder,request,writing=false) {
    let grant;
    try {
      const stored=await(await folder.getEntry(writing?writeArmFile:armFile)).read();
      if(stored.length<=2048)grant=JSON.parse(stored);
    }catch(_){}
    const wanted=writing?request.gradient_map_write.binding:request.gradient_map_probe;
    const now=Date.now();
    if(keys(grant)!==(writing?'before_hex,binding,expires_at_ms,schema,session':'binding,expires_at_ms,schema,session') ||
        grant.schema!==1 || grant.session!==session || writing && grant.before_hex!==request.gradient_map_write.before_hex ||
        !Number.isSafeInteger(grant.expires_at_ms) || grant.expires_at_ms>now+armLifetime ||
        request.expires_at_ms<now || grant.expires_at_ms<request.expires_at_ms || !validBinding(grant.binding) ||
        !bindingKeys.split(',').every(key=>grant.binding[key]===wanted[key]))
      throw Error('Gradient Map diagnostic is not armed for this isolated target');
    return grant;
  }
  function guard(target,history=target.history_id,writable=false) {
    const {app,constants}=ps,doc=app.activeDocument;
    const validEnum=constants.LayerKind.GRADIENTMAP!==undefined && constants.DocumentMode.RGB!==undefined &&
      constants.BitsPerChannelType.EIGHT!==undefined;
    const stem='wf6-rgb-ramp-'+target.fixture_id;
    if(!validEnum || app.documents.length!==2 || !doc || doc.id!==target.document_id ||
        ![stem,stem+'.png'].includes(doc.name) || doc.width!==96 || doc.height!==32 ||
        doc.mode!==constants.DocumentMode.RGB || doc.bitsPerChannel!==constants.BitsPerChannelType.EIGHT ||
        !Number.isSafeInteger(doc.activeHistoryState?.id) || history!==null && doc.activeHistoryState.id!==history ||
        doc.layers.length!==2 || doc.activeLayers.length!==1 ||
        doc.layers[0].id!==target.layer_id || doc.layers[1].id!==target.source_layer_id ||
        doc.activeLayers[0].id!==target.layer_id || doc.activeLayers[0].kind!==constants.LayerKind.GRADIENTMAP ||
        writable && doc.activeLayers[0].allLocked)
      throw Error('Isolated Gradient Map target no longer matches');
    const original=Array.from(app.documents).find(candidate=>candidate.id===target.original_document_id);
    if(!original || original.activeHistoryState?.id!==target.original_history_id || original.activeLayers.length!==1 ||
        original.activeLayers[0].id!==target.original_layer_id)
      throw Error('Original document snapshot no longer matches');
    return doc;
  }
  async function fixedDescriptor(target) {
    let rows;
    try {
      rows=await ps.action.batchPlay([{_obj:'get',_target:[{_ref:'layer',_id:target.layer_id},
        {_ref:'document',_id:target.document_id}],_options:{dialogOptions:'dontDisplay'}}],{});
    }catch(_) {throw Error('Photoshop could not read the fixed Gradient Map descriptor');}
    const row=Array.isArray(rows) && rows.length===1?rows[0]:null;
    if(!row || row._obj==='error' || row.layerID!==target.layer_id)throw Error('Fixed Gradient Map descriptor identity is unavailable');
    const adjustments=row.adjustment;
    if(!Array.isArray(adjustments) || adjustments.length!==1 || adjustments[0]?._obj!=='gradientMapClass')
      return {target,adjustment_count:Array.isArray(adjustments)?adjustments.length:null,descriptor:'unavailable'};
    const adjustment=adjustments[0],value=adjustment.legacyContentData;
    return {target,adjustment_count:1,descriptor:'gradientMapClass',descriptor_keys:keyNames(adjustment),
      legacy_content:rawBytes(value)};
  }
  function consume(target) {
    if(grants.has(target.grant_id))throw Error('Gradient Map diagnostic grant already consumed');
    grants.add(target.grant_id);
  }
  async function read(folder,request) {
    if(!accepts(request))throw Error('Invalid Gradient Map diagnostic request');
    const target=request.gradient_map_probe,grant=await arm(folder,request);
    consume(target);
    guard(target);
    const proof=await fixedDescriptor(target);
    const current=await arm(folder,request);
    if(current.expires_at_ms!==grant.expires_at_ms)throw Error('Gradient Map diagnostic grant changed during read');
    guard(target);
    return proof;
  }
  async function pendingPermit(folder,request) {
    let permit;
    try {
      const content=await(await folder.getEntry('gradient-map-write-'+request.id+'-permit.json')).read();
      if(content.length<=2048)permit=JSON.parse(content);
    }catch(_){}
    if(keys(permit)!=='before_hex,command,expires_at_ms,grant_id,id,operation,schema,session' || permit.schema!==1 ||
        !['command','expires_at_ms','id','operation','session'].every(key=>permit[key]===request[key]) ||
        permit.grant_id!==request.gradient_map_write.binding.grant_id || permit.before_hex!==request.gradient_map_write.before_hex)
      throw Error('Missing matching PendingUxp Gradient Map permit');
  }
  async function rawSnapshot(target,history=null,recordHistory=true) {
    const doc=guard(target,history,true),id=doc.activeHistoryState.id;
    const descriptor=await fixedDescriptor(target);
    guard(target,id,true);
    if(descriptor.descriptor!=='gradientMapClass' || descriptor.descriptor_keys.join(',')!=='_obj,legacyContentData' ||
        descriptor.legacy_content?.state!=='bytes')throw Error('Gradient Map write lacks a complete binary readback');
    const states=recordHistory?doc.historyStates:null;
    if(recordHistory && (!Number.isSafeInteger(states.length) || states.length<1 || states[states.length-1]?.id!==id))
      throw Error('Gradient Map diagnostic history is not a fresh branch tip');
    return {history:id, count:recordHistory?states.length:null,
      previous:recordHistory && states.length>1?states[states.length-2].id:null,raw:descriptor.legacy_content.hex};
  }
  async function nativeActiveTarget(target) {
    const rows=await ps.action.batchPlay([nativeSelectionProperty('documentID'),nativeSelectionProperty('targetLayersIDs'),
      nativeSelectionProperty('layerID',true)],{});
    const selected=rows?.[1]?.targetLayersIDs;
    if(!Array.isArray(rows) || rows.length!==3 || rows.some(row=>!row || row._obj==='error') ||
        rows[0].documentID!==target.document_id || rows[2].layerID!==target.layer_id || !Array.isArray(selected) ||
        selected.length!==1 || selected[0]?._ref!=='layer' || selected[0]._id!==target.layer_id)
      throw Error('Native Gradient Map document or selection changed before Set');
  }
  async function write(folder,request,onStage) {
    // Synchronous observation only. Never await a stage observer inside modal.
    const mark=stage=>{try{onStage?.(stage);}catch(_){}};
    let risk=false,started=false,rolledBack=null;
    try {
      if(!acceptsWrite(request))throw Error('Invalid Gradient Map diagnostic write');
      const {binding:target,before_hex:expected}=request.gradient_map_write,plan=changePlan(expected);
      mark('map-arm-before-modal');
      const grant=await arm(folder,request,true);
      mark('map-permit-before-modal');
      await pendingPermit(folder,request);
      consume(target);
      mark('map-target-before-modal');
      guard(target,target.history_id,true);
      mark('map-modal-requested');
      const outcome=await ps.core.executeAsModal(async context=>{
        mark('map-modal-entered');
        const current=()=>!context.isCancelled && Date.now()<=request.expires_at_ms;
        if(!current())throw Error('Gradient Map diagnostic expired before execution');
        mark('map-read-before');
        const before=await rawSnapshot(target,target.history_id);
        if(before.raw!==expected)throw Error('Gradient Map changed since the isolated read');
        mark('map-permit-in-modal');
        await pendingPermit(folder,request);
        mark('map-arm-in-modal');
        const stillArmed=await arm(folder,request,true);
        if(stillArmed.expires_at_ms!==grant.expires_at_ms || !current())throw Error('Gradient Map authorization changed');
        guard(target,target.history_id,true);
        risk=true; // If suspension itself fails, do not assert that its outcome is known.
        mark('map-suspend-history');
        const history=await context.hostControl.suspendHistory({documentID:target.document_id,name:'Gradient Map diagnostic'});
        let suspended=true;
        try {
          mark('map-read-suspended');
          const checked=await rawSnapshot(target,target.history_id,false);
          if(checked.raw!==expected || !current())throw Error('Gradient Map changed just before writing');
          // COM verified the adjustmentLayer ordinal. Fence the native active
          // target immediately before using it. Fixed IDs still own every RAW read.
          mark('map-native-selection');
          await nativeActiveTarget(target);
          if(!current())throw Error('Gradient Map diagnostic expired before active adjustment Set');
          guard(target,target.history_id,true);
          started=true;
          mark('map-set-target-enum');
          const result=await ps.action.batchPlay([structuredSet(plan.seed)],{});
          if(!Array.isArray(result) || result.length!==1 || !result[0] || result[0]._obj==='error')
            throw Error('Photoshop rejected the active Gradient Map Set');
          mark('map-read-applied');
          const applied=await rawSnapshot(target,null,false);
          if(applied.raw!==plan.after || !current())throw Error('Gradient Map color, seed or protected bytes do not match');
          suspended=false;
          mark('map-commit-history');
          await context.hostControl.resumeHistory(history,true);
          mark('map-read-committed');
          const committed=await rawSnapshot(target);
          if(committed.raw!==plan.after || committed.history===before.history ||
              committed.count!==before.count+1 || committed.previous!==before.history)
            throw Error('Gradient Map history commit could not be verified');
          // Only the successful return from executeAsModal proves modal exit.
          mark('map-await-modal-exit');
          return {verified:true,mode:'committed',target:request.target,grant_id:target.grant_id,before_hex:expected,
            after_hex:committed.raw,before_history:before.history,after_history:committed.history,
            before_count:before.count,after_count:committed.count,previous_history:committed.previous};
        } catch(error) {
          if(suspended)try {
            mark('map-rollback-history');
            await context.hostControl.resumeHistory(history,false);
            mark('map-read-rollback');
            const restored=await rawSnapshot(target,before.history);
            if(restored.raw===expected && restored.count===before.count && restored.previous===before.previous)
              rolledBack={verified:true,mode:'rolled-back',target:request.target,grant_id:target.grant_id,before_hex:expected,
                after_hex:restored.raw,before_history:before.history,after_history:restored.history,
                before_count:before.count,after_count:restored.count};
          }catch(_){} // Missing rollback attestation retains PendingUxp.
          // Return a proof only once the modal promise also returns normally.
          mark(rolledBack?'map-await-rollback-modal-exit':'map-await-failed-modal-exit');
          if(rolledBack)return rolledBack;
          throw error;
        }
      },{commandName:'Gradient Map diagnostic',timeOut:0});
      mark('map-modal-exited');
      return outcome;
    } catch(error) {
      const failure=Error(String(error));
      if(risk || started)failure.resultUnknown=true;
      else failure.notExecuted=true;
      mark(failure.resultUnknown?'map-result-unknown':'map-not-executed');
      throw failure;
    }
  }
  return {accepts,read,acceptsWrite,write};
}

module.exports={createGradientMapProbe};
