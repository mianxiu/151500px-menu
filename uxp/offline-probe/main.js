// Local PluginData transport with an optional loopback wake signal.
const {app} = require('photoshop');
const uxp = require('uxp');
const token = require('./probe-config.js');
const probeVersion = '0.3.368';
let moveGuard=null;
const smartPasteCommand = 'clipboard.smartPaste';
const mapWriteCommand = 'gradient.mapDiagnostic';
const clipboardPasteCommands = new Set(['pasteStyle','shape.pasteFill','shape.pasteFillStyle',
  'shape.pastePaint','shape.pasteStroke','shape.pasteStrokeColor']);
const session = String(Date.now()) + '-' + Math.random().toString(16).slice(2);
// Independent read-only mailbox; never enters modal execution or blocks commands.
let settledInputRead=null;
const inputTool=(()=>{
  const core=require('photoshop').core;
  let reading=false,lastId='',pendingReceipt=null;
  async function flushReceipt(folder){
    await record(folder,'input-tool-response.json',pendingReceipt);
    settledInputRead={id:pendingReceipt.id,completed_at_ms:pendingReceipt.completed_at_ms};
    pendingReceipt=null;
  }
  return async folder=>{
    if(reading)return;
    reading=true;
    try {
      if(pendingReceipt)await flushReceipt(folder);
      let request;
      try {const raw=await observerText(folder,'input-tool-request.json');if(raw.length>2048)return;request=JSON.parse(raw);}catch(_){return;}
      const now=Date.now();
      if(!request || typeof request!=='object' || Array.isArray(request) || request.schema!==1 || request.token!==token || request.session!==session ||
         typeof request.id!=='string' || !/^[0-9a-f]{32}$/.test(request.id) || request.id===lastId ||
         !Number.isFinite(request.expires_at_ms) || request.expires_at_ms>now+2000)return;
      lastId=request.id;
      const response={schema:1,id:request.id,session,token},observedAt=Date.now(),observation=++inputToolObservationSequence;
      try {
        if(request.expires_at_ms<now)throw Error('expired-before-read');
        const tool=await core.getActiveTool();
        // PS24 returns classId; the reference documents classID.
        const classID=tool?.classID ?? tool?.classId;
        if(typeof classID!=='string' || !/^[A-Za-z_][A-Za-z0-9_]{0,79}$/.test(classID) || typeof tool.isModal!=='boolean' ||
           tool.classID!==undefined && tool.classId!==undefined && tool.classID!==tool.classId)
          throw Error('Unsupported tool state: '+JSON.stringify({classID:String(classID).slice(0,80),isModal:String(tool?.isModal).slice(0,20),fields:Object.keys(tool || {}).slice(0,12)}));
        Object.assign(response,{phase:'completed',classID,isModal:tool.isModal});
      }catch(error){response.phase='failed';response.error=String(error).slice(0,240);}
      response.completed_at_ms=Date.now();
      if(response.phase==='completed')await publishInputToolState({classID:response.classID,isModal:response.isModal},observedAt,observation);
      pendingReceipt=response;
      await flushReceipt(folder);
    } finally {reading=false;}
  };
})();
// The backend needs the current tool and modal flag before a canvas click so
// InputContext can restore the canvas HIMC synchronously. Only a changed state
// is written; this is a read-only local file and never enters modal execution.
let inputToolStateSequence=0,inputToolStateWriting=false,inputToolStatePending=null,lastInputToolStateKey='';
let inputToolObservationSequence=0,lastInputToolObservation=0,lastInputToolWrite=0;
async function publishInputToolState(tool,observedAt=Date.now(),observation=++inputToolObservationSequence,force=false) {
  if(!heartbeatFolder)return;
  let value=tool;
  if(!value) {
    try {value=await require('photoshop').core.getActiveTool();} catch(_) {return;}
  }
  const classID=value?.classID ?? value?.classId;
  if(typeof classID!=='string' || !/^[A-Za-z_][A-Za-z0-9_]{0,79}$/.test(classID) || typeof value.isModal!=='boolean')return;
  // A host read may finish after a newer read has already published its tool.
  if(observation<lastInputToolObservation)return;
  lastInputToolObservation=observation;
  if(value.isModal)deferCanvasObservation();
  moveGuard?.tool(classID,value.isModal);
  const key=classID+'|'+value.isModal;
  if(!force && key===lastInputToolStateKey && !inputToolStatePending && observedAt-lastInputToolWrite<400)return;
  inputToolStatePending={schema:1,session,token,sequence:++inputToolStateSequence,tool:classID,
    isModal:value.isModal,created_at_ms:observedAt,settled_read:settledInputRead};
  if(inputToolStateWriting)return;
  inputToolStateWriting=true;
  try {
    while(inputToolStatePending) {
      const written=inputToolStatePending;
      await record(heartbeatFolder,'input-tool-state.json',written);
      lastInputToolStateKey=written.tool+'|'+written.isModal;
      lastInputToolWrite=written.created_at_ms;
      if(inputToolStatePending===written)inputToolStatePending=null;
    }
  } catch(error) {
    lastInputToolStateKey='';
    console.log('Input tool state unavailable',String(error));
  } finally {inputToolStateWriting=false;}
}
const textToolClassIDs=new Set(['typeCreateOrEditTool','typeVerticalCreateOrEditTool','typeCreateMaskTool','typeVerticalCreateMaskTool','typeMaskTool','typeVerticalMaskTool']);
let inputToolEventSequence=0,inputToolEventWriting=false,inputToolEventPending=null;
async function inputToolEvent(event,descriptor,activeTool) {
  const state=descriptor?.state?._value;
  if(!heartbeatFolder || event!=='toolModalStateChanged' || descriptor?.kind?._value!=='tool' ||
     !['enter','exit'].includes(state))return;
  const stamp=Date.now(), sequence=++inputToolEventSequence;
  let tool=descriptor?.tool?.ID;
  if(tool!=='txBx'){
    // Four-character event IDs vary by tool/provider. Authenticate a
    // non-legacy event with the actual active tool and the same modal state.
    const active=await activeTool;
    tool=active?.classID ?? active?.classId;
    if(sequence!==inputToolEventSequence || !textToolClassIDs.has(tool) || active.isModal!==(state==='enter'))return;
  }
  inputToolEventPending={schema:1,session,token,sequence,state,tool,kind:'tool',created_at_ms:stamp};
  if(inputToolEventWriting)return;
  inputToolEventWriting=true;
  try {
    while(inputToolEventPending) {
      const value=inputToolEventPending;
      await record(heartbeatFolder,'input-tool-event.json',value);
      if(inputToolEventPending===value)inputToolEventPending=null;
    }
  } finally {inputToolEventWriting=false;}
}
const hostVersion=uxp.host?.version;
const previewHost=require('photoshop');
const hasActions=typeof previewHost.action?.batchPlay==='function';
const modalActions=hasActions && typeof previewHost.core?.executeAsModal==='function';
// Prefer the normal DOM. An action-only host must obtain native selection IDs.
const nativeSelection=hasActions && !('activeDocument' in app);
const officialRedraw=typeof previewHost.core?.redrawDocument==='function';
const legacyPreview=!officialRedraw && typeof previewHost.core?.executeAsModal==='function';
const nativeGradientView=legacyPreview && modalActions;
const gradientMapCommit=modalActions;
let gradientMapProbe;
function mapProbe() {
  if(!gradientMapProbe)gradientMapProbe=labels.createGradientMapProbe(token);
  return gradientMapProbe;
}
const labels = require('./labels.js')(require('photoshop'), session, {legacyPreview,nativeGradientView,nativeSelection,hostVersion,gradientMapCommit,
  saveProof:modalActions && typeof previewHost.constants?.PNGMethod?.QUICK!=='undefined'?saveProof:undefined});
const gradientMapCommitAvailable=gradientMapCommit && typeof labels.gradientMap?.observe==='function' &&
  typeof labels.gradientMap?.apply==='function' && typeof labels.gradientMap?.accepts==='function';
const seen = new Set();
let sequence = 0;
let running = false;
let lastRequest = null;
let lastHeartbeat = 0;
let pluginManifest = null;
let contextReadAt=0,contextWriteAt=0,contextSignature='';
let contextGeneration=0;
let contextInterval=100;
// Notifications invalidate the observation. A bounded fallback detects
// silent script changes; no idle observation authorizes a write.
let groupBurstUntil=0,groupWakeUntil=0,groupObservation=null,groupPollMissed=false;
const activity={full_reads:0,id_checks:0,idle_middle:0,idle_descriptors:0,idle_fallback:0,
  observer_scans:0,observer_path_reads:0,command_checks:0,event_wakes:0,command_wakes:0,menu_wakes:0};
let observation={activity};
let pendingResponse=null;
let completedReceipts=[];
let lastWorkAt=0,gradientNavigationUntil=0;
// Only optional layer/metadata work yields to redraw. Explicit commands,
// menu reads, input protection and completion receipts have their own paths.
let canvasBusyUntil=0,lastSetAt=0;
function deferCanvasObservation(){
  canvasBusyUntil=Date.now()+320;
}
function rotationHandoff(request,response) {
  const result=response.result,gesture=result?.preview?.native_rotate_ready;
  // handoff consumes rotation_exit before serialization. Only the verified
  // rollback and its positive gesture id attest that Rotate is now active.
  return nativeGradientView && request.command==='shape.preview' &&
    request.gradient_view_v1===true && response.phase==='completed' &&
    result?.verified===true && result.cancelled===true && result.rollback_verified===true &&
    Number.isInteger(gesture) && gesture>0 && gesture<=0xffffffff;
}
function navigationOnly(request) {
  return nativeGradientView && (
    request.command==='gradient.restoreTool' ||
    request.command==='layer.frame' && request.gradient_frame===true ||
    request.operation==='inspect' && request.gradient_view_target!==undefined);
}
let menuRefreshId='',deferredMenuShape=null;
let searchRefreshId='';
let heartbeatValue=null;
let heartbeatFolder=null,heartbeatWriting=false,metadataReadAt=0;
let interfacePreferencesValue=null;
let interfaceTheme=null;
let interfaceThemeProbe=null;
function localInterfaceTheme() {
  try {
    if(typeof document==='undefined' || typeof getComputedStyle!=='function') {
      observation.interface_theme={source:'css-media',available:false,reason:'no-dom'};return;
    }
    if(!interfaceThemeProbe) {
      const root=document.head||document.body;if(!root || !document.body)return;
      const style=document.createElement('style'),probe=document.createElement('div');
      probe.id='photoshop-menu-theme-probe';probe.style.display='none';
      style.textContent=['lightest','light','dark','darkest'].map((name,i)=>
        '@media (prefers-color-scheme: '+name+') { #photoshop-menu-theme-probe { width: '+(i+1)+'px; } }').join('\n');
      root.appendChild(style);document.body.appendChild(probe);interfaceThemeProbe=probe;
    }
    const width=getComputedStyle(interfaceThemeProbe).width;
    const theme=['light','light-gray','dark-gray','dark'][parseFloat(width)-1];
    observation.interface_theme={source:'css-media',width:String(width).slice(0,20),available:!!theme};
    if(theme && theme!==interfaceTheme) {
      interfaceTheme=theme;
      if(interfacePreferencesValue)interfacePreferencesValue={...interfacePreferencesValue,ui_theme:theme};
      if(heartbeatValue)heartbeatValue={...heartbeatValue,ui_theme:theme};
      lastHeartbeat=0;
    }
  } catch(error) {observation.interface_theme={source:'css-media',available:false,error:String(error).slice(0,200)};}
}
let activeExecution=null,executionPulseRunning=false;
// This pulse performs only local file I/O. A pending Photoshop await must not
// hide which original operation owns the host, or masquerade as fresh layer data.
async function executionPulse() {
  if(!activeExecution || executionPulseRunning)return;
  executionPulseRunning=true;
  try {
    const current=activeExecution;
    await record(current.folder,'execution-'+current.id+'.json',{
      schema:1,id:current.id,session,operation:current.operation,command:current.command,
      stage:current.stage,stage_started_at_ms:current.stageAt,seq:current.seq,
      phase:'running',plugin_time_ms:Date.now()});
  } catch(error) {console.log('Execution pulse unavailable',String(error));}
  finally {executionPulseRunning=false;}
}
function markExecutionStage(stage,seq) {
  if(!activeExecution)return;
  activeExecution.stage=stage;activeExecution.stageAt=Date.now();
  if(Number.isSafeInteger(seq))activeExecution.seq=seq;
}
async function executionStage(stage,seq) {
  markExecutionStage(stage,seq);
  // Detailed durable checkpoints are opt-in for owned test documents only.
  // Normal dragging does not add per-frame filesystem writes.
  if(activeExecution?.trace)await executionPulse();
}
function boundedPreviewRead(read,timeout=250) {
  let pending=null;
  const expired={};
  return async()=>{
    // Only local mailbox I/O can be timed out here. Photoshop mutations and
    // redraw calls must always remain awaited until their actual outcome.
    // Reuse an unresolved read rather than accumulating abandoned file reads.
    if(!pending) {
      pending=Promise.resolve().then(read).then(value=>({value}),()=>({value:null}));
    }
    let timer;const current=pending;
    try {
      const result=await Promise.race([current,new Promise(resolve=>{timer=setTimeout(()=>resolve(expired),timeout);})]);
      if(result===expired)return null;
      // Retain late data until it is consumed. Clearing on resolution would
      // lose every frame if disk latency consistently just exceeded timeout.
      if(pending===current)pending=null;
      return result.value;
    }
    finally {clearTimeout(timer);}
  };
}
function layerReadCheckpoint(poll) {
  let last=-Infinity;
  return async function checkpoint(force=false) {
    const now=Date.now();
    // Consecutive host reads share a 12 ms polling window; publication always checks again.
    if(!force && now>=last && now-last<12)return;
    last=now;
    await poll();
  };
}
function validSmartCopy(request) {
  const value=request.clipboard_smart_copy,target=value?.target;
  if(Object.keys(request).sort().join(',')!=='clipboard_smart_copy,expires_at_ms,id,operation,session,token' ||
      request.operation!=='inspect' || request.session!==session || !/^[0-9a-f]{32}$/.test(request.id) ||
      !value || typeof value!=='object' || Array.isArray(value))return false;
  const keys=Object.keys(value).sort().join(',');
  if(!keys)return true;
  if(keys==='direct')return /^(copyStyle|shape\.copy(?:Fill|FillStyle))$/.test(value.direct);
  if(typeof value.command!=='string' || target?.session!==session ||
      !Number.isSafeInteger(target.document_id) || target.document_id<=0 ||
      !Number.isSafeInteger(target.active_layer_id) || target.active_layer_id<=0 ||
      !Array.isArray(target.layer_ids) || target.layer_ids.length!==1 || target.layer_ids[0]!==target.active_layer_id)
    return false;
  if(keys==='command,target')return /^shape\.copy(Fill|Paint|Stroke|StrokeColor)$/.test(value.command);
  return keys==='cache_token,command,target' &&
    /^(copyStyle|shape\.copy(Fill|FillStyle|Paint|Stroke|StrokeColor))$/.test(value.command) &&
    typeof value.cache_token==='string' && value.cache_token.length<=128 && value.cache_token.startsWith(session+':clipboard:');
}
// Rejected packets stay on disk for their owner, but cannot reserve the host.
let ignoredCommandRaw=null;
// Read the current path after each atomic replacement. Never retain a file
// handle across publications or cache the contents of an unseen request.
let commandFS=null;
try{const fs=require('fs');if(typeof fs.readFile==='function')commandFS=fs;}catch(_){}
async function commandText(folder){
  if(commandFS){
    try{
      const text=await commandFS.readFile('plugin-data:/probe-request.json',{encoding:'utf-8'});
      if(typeof text==='string')return text;
    }catch(_){}
    // A missing mailbox at startup is normal. Only fall back permanently
    // when the storage API can read a file which the path API cannot.
    const text=await (await folder.getEntry('probe-request.json')).read();
    commandFS=null;
    return text;
  }
  return (await folder.getEntry('probe-request.json')).read();
}
async function readCommand(folder) {
  activity.command_checks++;
  try {
    const raw=await commandText(folder);
    if(raw.length>65536 || raw===ignoredCommandRaw)return null;
    const command=JSON.parse(raw);
    if(!command || command.known_style_paste!==undefined)return null;
    // Only these rejections are permanent for the lifetime of this session.
    // A checkpoint seeing a new command or a future deadline cannot consume it.
    if(raw.length<=4096 && (seen.has(command.id) || command.session && command.session!==session)){
      ignoredCommandRaw=raw;
      return null;
    }
    const arrange=command.operation==='set_label' && command.command==='layer.arrange';
    const move=command.operation==='set_label' && command.command==='layer.moveToTarget' ||
      command.operation==='inspect' && command.layer_move!==undefined;
    const largeGradient=command.operation==='set_label' && ['gradient.pasteLayers','gradient.effect','shape.paint','shape.preview','shape.legacy.preview'].includes(command.command);
    const limit=arrange?65536:move?32768:largeGradient?16384:4096;
    if(raw.length>limit)return null;
    if(command.token!==token || command.session && command.session!==session ||
       !['inspect','capture','set_label','new_document'].includes(command.operation) ||
       typeof command.id!=='string' || command.id.length>128 || seen.has(command.id) ||
       !Number.isFinite(command.expires_at_ms) || command.expires_at_ms>Date.now()+30000)return null;
    if(['set_label','new_document'].includes(command.operation) && !/^[0-9a-f]{32}$/.test(command.id))return null;
    if(command.gradient_map_probe!==undefined && !mapProbe().accepts(command))return null;
    if((command.command===mapWriteCommand || command.gradient_map_write!==undefined) && !mapProbe().acceptsWrite(command))return null;
    if((command.command==='gradient.map' || command.gradient_map!==undefined || command.gradient_map_target!==undefined) &&
        (!gradientMapCommitAvailable || !labels.gradientMap.accepts(command)))return null;
    if(command.clipboard_smart_copy!==undefined && !validSmartCopy(command))return null;
    if(command.command===smartPasteCommand &&
        (Object.keys(command).sort().join(',')!=='capture_current,capture_session,command,expires_at_ms,id,operation,session,token' ||
         command.operation!=='set_label' || command.session!==session ||
         command.capture_session!==session || command.capture_current!==true))return null;
    return command;
  }catch(_){return null;}
}
function menuReadPending(request,now) {
  if(request?.token!==token || request.session!==session || !/^[0-9a-f]{32}$/.test(request.id) ||
     !Number.isFinite(request.expires_at_ms))return false;
  if(deferredMenuShape?.id===request.id)
    return deferredMenuShape.expires===request.expires_at_ms && deferredMenuShape.notBefore===request.shape_not_before_ms;
  return request.id!==menuRefreshId && request.expires_at_ms>=now && request.expires_at_ms<=now+10000;
}
async function refreshMenuContext(folder,now,onCommand) {
  let request;
  try {request=JSON.parse(await observerText(folder,'menu-context-request.json'));}catch(_){return false;}
  const pending=menuReadPending(request,now);
  if(!pending || deferredMenuShape?.id!==request.id)deferredMenuShape=null;
  if(!pending)return false;
  const deferred=deferredMenuShape;
  if(deferred && !deferred.ready && Date.now()<deferred.notBefore)return true;
  const started=deferred?.started??Date.now();
  let generation=deferred?.generation??contextGeneration;
  const stillCurrent=()=>generation===contextGeneration;
  // Only this reader writes the result, from acceptance through enrichment.
  // Reuse its entry so publication needs no async file open after validation.
  const writeMenu=deferred?.writeMenu??requestWriter(folder,'menu-context-result.json',true);
  // Re-resolve both files on every check. Support for one mailbox does
  // not imply support for the other, and neither holds an open handle.
  const timing={checkpoint_ms:0,menu_path_reads:0,heartbeat_ms:0,request_ms:0,cancel_ms:0,command_ms:0};
  const readCurrent=currentFileReader(folder,'menu-context-request.json',true,timing);
  // Yield only between read-only host calls. Never abandon a Photoshop call
  // or consume/replay an operation here: the dispatcher must read it again.
  const readCancel=currentFileReader(folder,'menu-context-cancel.json',true,timing);
  const checkpoint=layerReadCheckpoint(async()=>{
    const checking=Date.now();
    await readHeartbeat(folder);
    const heartbeatDone=Date.now();
    let current,cancel;
    try {current=JSON.parse(await readCurrent());}catch(_){}
    const currentDone=Date.now();
    try {cancel=JSON.parse(await readCancel());}catch(_){}
    const cancelDone=Date.now();
    const command=await readCommand(folder);
    const commandDone=Date.now();
    timing.heartbeat_ms+=heartbeatDone-checking;
    timing.request_ms+=currentDone-heartbeatDone;
    timing.cancel_ms+=cancelDone-currentDone;
    timing.command_ms+=commandDone-cancelDone;
    timing.checkpoint_ms+=commandDone-checking;
    let reason='';
    // expires_at_ms limits acceptance, not an already accepted read. A large
    // snapshot may finish later, with fresh identity/capability validation.
    // Still bound the read itself and yield immediately to close/new commands.
    if(Date.now()-started>30000)reason='read-timeout';
    else if(current?.token!==token || current?.session!==session || current?.id!==request.id ||
        deferred && (current.expires_at_ms!==deferred.expires || current.shape_not_before_ms!==deferred.notBefore))reason='superseded';
    else if(cancel?.token===token && cancel?.session===session && cancel?.id===request.id)reason='closed';
    else if(command && command.expires_at_ms>=Date.now())reason='command';
    if(reason){const error=Error('Menu read yielded: '+reason);error.menuReadInterrupted=true;
      // A competing command may arrive before any usable selection was published.
      // Leave this still-open read eligible for the next idle poll in that case.
      if(reason==='command')onCommand();
      else {
        menuRefreshId=request.id;
        if(deferredMenuShape?.id===request.id)deferredMenuShape=null;
      }
      observation.menu={...observation.menu,interrupted:reason,elapsed_ms:Date.now()-started,completed_at_ms:Date.now()};throw error;}
  });
  let {context,basic,readDone}=deferred||{};
  let needsShape=!!deferred,needsText=false;
  if(deferred){
    let matches;
    try{
      await checkpoint(true);
      if(generation===contextGeneration){
        if(nativeSelection){
          const current=await labels.selectionContextFresh(checkpoint);
          await checkpoint(true);
          matches=current.document_id===context.document_id && current.layer_ids.join(',')===context.layer_ids.join(',');
        }else matches=labels.selectionMatches(context);
      }
    }catch(error){
      if(error.menuReadInterrupted)return true;
      deferredMenuShape=null;
      throw error;
    }
    deferredMenuShape=null;
    if(!matches || generation!==contextGeneration)return true;
  }else{
    try {
      await checkpoint();
      // Acknowledge acceptance before the first DOM snapshot, which can outlive
      // the request's acceptance window on a slow host.
      const ackStart=Date.now();
      await writeMenu({schema:1,session,
        menu_request_id:request.id,menu_phase:'reading',started_at_ms:started});
      timing.reading_ack_ms=Date.now()-ackStart;
      generation=contextGeneration;
      context=await labels.selectionContextFresh(checkpoint);await checkpoint(true);
      // Host identity checks precede the final asynchronous mailbox poll.
      // Even a same-layer change (locks, undo) can invalidate capabilities.
      if(!stillCurrent())throw Error('读取期间图层状态已改变');
      readDone=Date.now();
      needsShape=!context.locked && !context.background && (context.kind==='shape-fill' && context.layer_ids.length===1 || context.layer_ids.length>=2 && context.layer_ids.length<=128);
      needsText=context.kind==='smart' && context.layer_ids.length===1 && !context.locked;
      const styleOnly=!context.locked && !context.background && context.layer_ids.length===1 &&
        ['pixel','text','group','smart','adjustment'].includes(context.kind) && labels.gradientStyleEligible?.(context);
      basic={...context,...(styleOnly?{gradient_invitation:'style'}:{}),shape_editor:{available:false},schema:1,plugin_time_ms:readDone,
        menu_request_id:request.id,menu_phase:needsShape||needsText?'basic':'completed',timings_ms:{selection_ms:readDone-started,...timing}};
      await writeMenu(basic);
    }catch(error) {
      if(error.menuReadInterrupted)return true;
      menuRefreshId=request.id;
      const errMsg=String(error?.message||error||'图层读取失败').slice(0,200);
      observation.menu={selection_ms:Date.now()-started,error:errMsg,completed_at_ms:Date.now()};
      try {
        await writeMenu({schema:1,session,
          menu_request_id:request.id,menu_phase:'error',error:errMsg,plugin_time_ms:Date.now()});
      } catch(_) {}
      return true;
    }
    menuRefreshId=request.id;
    observation.menu={selection_ms:readDone-started,completed_at_ms:readDone,phase:basic.menu_phase};
    if(!stillCurrent())return true;
    // Open notifications can be missing. A fresh selection disproves a
    // cached empty workspace. Let the next idle poll read the real title
    // after the interactive work, without inventing document metadata.
    if(context.layer_ids.length && Number.isSafeInteger(context.document_id) &&
       typeof heartbeatValue?.document_name!=='string')metadataReadAt=0;
    contextReadAt=readDone;
    await record(folder,'layer-context.json',basic,stillCurrent);
    if(!stillCurrent())return true;
    const notBefore=request.shape_not_before_ms,remaining=Number.isSafeInteger(notBefore)?notBefore-Date.now():0;
    if(needsShape && remaining>0 && remaining<=45 && notBefore<=request.expires_at_ms){
      const wait={id:request.id,expires:request.expires_at_ms,notBefore,started,generation,context,basic,readDone,writeMenu};
      deferredMenuShape=wait;
      // The normal command-first runner owns the continuation. No host call
      // or runner reservation remains active while the chord can arrive.
      setTimeout(()=>{
        if(deferredMenuShape!==wait)return;
        wait.ready=true;
        return probe('poll');
      },remaining);
      return true;
    }
  }
  if(needsText){
    let xmp=null;
    try{await checkpoint(true);xmp=await labels.observeTextSource(context);await checkpoint(true);}
    catch(error){if(error.menuReadInterrupted)return true;}
    if(stillCurrent())
      await writeMenu({...basic,text_source_xmp:xmp,menu_phase:'completed'});
  }else if(needsShape) {
    const details={};
    let shape={available:false},error='',invitation='';
    try {await checkpoint(true);shape=await labels.observeShape(context,true,null,checkpoint,true);await checkpoint(true);
      if(shape.available && context.layer_ids.length===1 && labels.gradientInvitation){
        invitation=await labels.gradientInvitation(context,shape,details);await checkpoint(true);
      }}
    catch(e){if(e.menuReadInterrupted)return true;error=String(e).slice(0,200);}
    if(!stillCurrent())return true;
    let nativeLatest=null;
    if(nativeSelection){try{nativeLatest=await labels.selectionContextFresh(checkpoint);}catch(e){if(e.menuReadInterrupted)return true;throw e;}}
    const matches=nativeLatest?nativeLatest.document_id===context.document_id && nativeLatest.layer_ids.join(',')===context.layer_ids.join(','):labels.selectionMatches(context),done=Date.now();
    observation.menu={...observation.menu,shape_ms:done-readDone,shape_error:error,selection_changed:!matches,phase:'completed'};
    // A slow optional read needs fresh eligibility, not a fresh timestamp on
    // old locks/capabilities. A changed identity never enables the editor.
    if(matches) {
      let latest;
      try {latest=nativeLatest || (done-readDone>=1000?await labels.selectionContextFresh(checkpoint):context);}
      catch(error){if(error.menuReadInterrupted)return true;throw error;}
      try {await checkpoint(true);}catch(error){if(error.menuReadInterrupted)return true;throw error;}
      if(stillCurrent() && latest.document_id===context.document_id && latest.layer_ids.join(',')===context.layer_ids.join(','))
        await writeMenu({...basic,...latest,plugin_time_ms:done-readDone>=1000?Date.now():readDone,
          ...(invitation?{gradient_invitation:invitation,...details}:{}),shape_editor:shape,menu_phase:'completed',timings_ms:{...basic.timings_ms,shape_ms:done-readDone}});
    }
  }
  return true;
}
async function refreshLayerSearch(folder,now,priorityCheckpoint) {
  let request;
  try {request=JSON.parse(await observerText(folder,'layer-search-request.json'));}catch(_){return false;}
  if(request.token!==token||request.session!==session||!/^[0-9a-f]{32}$/.test(request.id)||request.id===searchRefreshId||!Number.isFinite(request.expires_at_ms)||request.expires_at_ms<now||request.expires_at_ms>now+30000)return false;
  searchRefreshId=request.id;
  async function checkpoint() {
    await priorityCheckpoint();
    let current;
    try {current=JSON.parse(await(await folder.getEntry('layer-search-request.json')).read());}catch(_){}
    if(current?.id!==request.id||current?.token!==token||current?.session!==session||Date.now()>request.expires_at_ms)throw Error('搜索已取消或超时，请重新搜索');
  }
  const result={schema:1,id:request.id,session};
  try {result.result=request.preview?await labels.previewLayer(request.preview,checkpoint):await labels.searchLayers(request.query,checkpoint);await checkpoint();}
  catch(error){result.error=error.menuReadInterrupted?'菜单或操作已优先执行，请重新搜索':error.message||String(error);}
  await record(folder,'layer-search-result.json',result);
  return true;
}
let finalResultWritten=null,pendingCompletion=null,completionContext=null;
let completionScheduled=false,completionRunning=false;
const retainCompletedReceipts=64,receiptCleanupBatch=4;

function layerContextSnapshot(value,now) {
  return {...value,move_marker:moveGuard?.current(),isolation_id:labels.isolationID(value.document_id),shape_editor:{available:false},
    schema:1,plugin_time_ms:now};
}
function rememberCompletion(response,request) {
  const smartPaste=request.command==='clipboard.smartPaste';
  const refresh=response.phase==='completed' && !navigationOnly(request) && !rotationHandoff(request,response) &&
    (!labels.isShapeTool(request.command) || response.result?.selection_cleared===true) &&
    (!smartPaste || response.result?.executed && !response.result.cancelled);
  if(refresh && request.command==='collapseGroups' && request.capture_current===true &&
     response.result?.verified && !nativeSelection){
    const now=Date.now();
    groupBurstUntil=now+1600;
    // Cover both the return chord and a new fold after switching layers.
    groupWakeUntil=now+1200;
  }else groupBurstUntil=groupWakeUntil=0;
  groupObservation=null;
  const prepared=refresh && !nativeSelection?response.result?.selection_context:null;
  pendingCompletion={response,refresh,prepared,generation:contextGeneration,retainUntil:request.expires_at_ms};
  // Preserve a cheap inline snapshot for callers already given a verified
  // single-layer result. Never wait for a new Photoshop read or file here.
  // Smart paste can return its exact transaction receipt before doing
  // another Photoshop selection read. The deferred refresh verifies it.
  if(!smartPaste && prepared?.session===session && prepared.layer_ids?.length===1)try {
    if(labels.selectionMatches(prepared))response.layer_context=layerContextSnapshot(prepared,Date.now());
  }catch(_){}
}
async function writeResult(folder,response,groupFile) {
  if(groupFile)await groupFile.write(JSON.stringify(response));
  else await record(folder,'result-'+response.id+'.json',response);
}
async function finishResponse(folder,response,groupFile=null) {
  // Store the final outcome before the compatibility response slot. If storage
  // is temporarily unavailable, retain the outcome in memory and only retry
  // writing that outcome, never run the Photoshop command again.
  if(finalResultWritten!==response){
    await writeResult(folder,response,groupFile);
    finalResultWritten=response;
  }
  await record(folder,'probe-response.json',response);
  finalResultWritten=null;
  pendingResponse=null;
  if(activeExecution?.id===response.id)activeExecution=null;
  const hint=pendingCompletion?.response===response?pendingCompletion:null;
  pendingCompletion=null;
  completionContext=hint?.refresh?hint:null;
  if(!response.result_unknown && ['completed','failed'].includes(response.phase))
    completedReceipts.push({id:response.id,retainUntil:hint?.retainUntil??Date.now()});
  scheduleCompletionWork(folder);
}

function completionBusy(){return running || activeExecution || pendingResponse;}
function receiptDue(){return completedReceipts.length>retainCompletedReceipts && completedReceipts[0].retainUntil<Date.now();}
function scheduleCompletionWork(folder) {
  if(completionScheduled || completionRunning || activeExecution || pendingResponse || !completionContext && !receiptDue())return;
  completionScheduled=true;
  setTimeout(()=>{
    completionScheduled=false;
    return runCompletionWork(folder).catch(error=>console.log('Completion work unavailable',String(error)));
  },0);
}
async function completionPriority(folder,onCommand) {
  const command=await readCommand(folder),now=Date.now();
  if(command && command.expires_at_ms>=now){onCommand?.(command);return true;}
  try {
    const raw=await(await folder.getEntry('menu-context-request.json')).read();
    if(raw.length>16384)return false;
    const menu=JSON.parse(raw);
    return menuReadPending(menu,now);
  }catch(_){return false;}
}
async function ownsCompletionMailbox(folder) {
  try {
    const raw=await(await folder.getEntry('probe-last.json')).read();
    return raw.length<=32768 && JSON.parse(raw)?.session===session;
  }catch(_){return false;}
}
async function runCompletionWork(folder) {
  if(completionRunning || completionBusy())return;
  completionRunning=true;
  let cleaned=0,commandWaiting=false;
  try {
    if(!await ownsCompletionMailbox(folder) || completionBusy())return;
    const work=completionContext;
    if(work){
      const priority=await completionPriority(folder,command=>{
        commandWaiting=command.operation==='set_label' && command.command==='collapseGroups' && command.capture_current===true;
      });
      if(completionBusy() || completionContext!==work)return;
      if(priority){
        // A command may already be waiting before the first completion read.
        // Release the reader and revalidate it now, just as at a checkpoint.
        if(commandWaiting)return probe('poll');
        return;
      }
      // Reserve the one Photoshop reader while checking/cooperating at the
      // same host-read boundaries as an ordinary idle selection refresh.
      running=true;
      const generation=contextGeneration;
      const checkpoint=async()=>{
        const owned=await ownsCompletionMailbox(folder);
        const priority=await completionPriority(folder,()=>{commandWaiting=true;});
        const reason=!owned?'session-changed':priority?'interactive-request':generation!==contextGeneration?'selection-changed':'';
        if(reason){const error=Error('Completion read yielded');error.menuReadInterrupted=true;error.reason=reason;throw error;}
      };
      try {
        const value=await updateLayerContext(folder,Date.now(),true,work.generation===generation?work.prepared:null,checkpoint);
        if(value && completionContext===work)completionContext=null;
      }catch(error){if(!error.menuReadInterrupted)throw error;}
      finally{running=false;}
    }
    while(cleaned<receiptCleanupBatch && receiptDue() && !completionBusy()){
      if(!await ownsCompletionMailbox(folder) || await completionPriority(folder) || completionBusy())break;
      if(!await pruneCompletedReceipt(folder,completedReceipts[0].id))break;
      completedReceipts.shift();cleaned++;
    }
  }finally{completionRunning=false;drainWake();}
  // A command arrived while the completion reader held the worker. Release
  // it first and re-read the mailbox through the ordinary validation path.
  if(commandWaiting && !completionBusy())return probe('poll');
  // An intervening command, expiry or interrupted refresh is retried by the
  // ordinary poll, not by a timer spinning against a busy Photoshop worker.
  if(cleaned===receiptCleanupBatch)scheduleCompletionWork(folder);
}
async function pruneCompletedReceipt(folder,id) {
  // The queue holds no accepted, unknown, unpublished or other-session
  // requests. Recheck disk identity before deleting a family, not just its name.
  if(!/^[0-9a-f]{32}$/.test(id))return true;
  const name=`result-${id}.json`;
  let result;
  try {
    const raw=await(await folder.getEntry(name)).read();
    if(raw.length>524288)return true;
    result=JSON.parse(raw);
  }catch(_){return true;}
  if(result?.schema!==1 || result.id!==id || result.session!==session || result.result_unknown ||
      !['completed','failed'].includes(result.phase))return true;
  let splitFiles=[];
  try {
    const raw=await(await folder.getEntry(`legacy-prepared-${id}.json`)).read();
    if(raw.length<=2097152){
      const receipt=JSON.parse(raw),groups=receipt.prepared?.split_groups;
      if(receipt.id===id && receipt.session===session && Array.isArray(groups) && groups.length>=2 && groups.length<=64){
        const stages=['before-split',...groups.flatMap((_,i)=>['group-'+i,'reference-'+i,'render-'+i])];
        splitFiles=stages.flatMap(stage=>[`text-object-${stage}-${id}.pdf`,
          `text-object-${stage}-hash-request-${id}.json`,`text-object-${stage}-hash-response-${id}.txt`]);
      }
    }
  }catch(_){}
  const files=[...splitFiles,`text-proof-${id}.png`,`text-object-page-${id}.html`,
    ...['text-object-hash-request','text-object-before-hash-request','text-object-rollback-hash-request',
      'mask-preview','mask-preview-status','preview-progress','execution','legacy-result','legacy-exited','text-object-layout',
      'text-object-input','text-object-expected','text-object-final','legacy-prepared'].map(prefix=>`${prefix}-${id}.json`),
    ...['text-object-hash-response','text-object-before-hash-response','text-object-rollback-hash-response'].map(prefix=>`${prefix}-${id}.txt`),
    ...['text-object-before-current','text-object-rollback','text-object-render','text-object-before','text-object'].map(prefix=>`${prefix}-${id}.pdf`),name];
  for(const file of files){
    if(completionBusy())return false;
    let entry;
    try{entry=await folder.getEntry(file);}catch(_){continue;}
    if(completionBusy())return false;
    // The final result and acceptance fence are removed last. A failed
    // companion deletion retains them for the next bounded idle cleanup.
    if(file===name && (!await ownsCompletionMailbox(folder) || completionBusy()))return false;
    try{await entry.delete();}catch(_){return false;}
  }
  return true;
}
async function updateLayerContext(folder,now,force=false,prepared=null,checkpoint=null) {
  if(!force && now-contextReadAt<contextInterval)return;
  const generation=contextGeneration;
  contextReadAt=now;
  const previous=groupObservation;
  const listening=observation.notifications?.state==='ready';
  if(!force && previous && generation===previous.generation && (listening || now<groupBurstUntil) &&
     now>=previous.readAt && now-previous.readAt<1000){
    // Always take the first check at 100ms. Back off only on an exact match,
    // without moving the deadline for a full read of locks and capabilities.
    try {
      activity.id_checks++;
      if(await labels.groupSelectionUnchanged(previous) && contextGeneration===generation){
        if(listening)contextInterval=Math.min(now<groupBurstUntil?225:425,previous.readAt+1000-now);
        return;
      }
    } catch(_){}
    labels.observeGroups?.(null);
  }
  groupObservation=null;
  let value;
  let error='';
  let selectionChanged=false;
  let skipMiddle=previous?.generation===generation && previous.skipMiddle;
  try {
    const readCheckpoint=checkpoint && layerReadCheckpoint(checkpoint);
    if(prepared && !nativeSelection && labels.selectionMatches(prepared))value=prepared;
    else {
      activity.full_reads++;
      if(hostVersion==='24.0.1' && !nativeSelection && !force && listening && previous?.generation===generation &&
          previous.middle && !skipMiddle && labels.idleMiddleSelection){
        try {value=await labels.idleMiddleSelection(previous,readCheckpoint,activity);}
        catch(e){if(e.menuReadInterrupted)throw e;}
        if(value)activity.idle_middle++;
        else {activity.idle_fallback++;skipMiddle=true;}
      }
      if(!value)value=await labels.selectionContextFresh(readCheckpoint);
    }
    if(readCheckpoint)await readCheckpoint(true);
  }
  catch(e) {if(e.menuReadInterrupted){observation.background={interrupted:e.reason,elapsed_ms:Date.now()-now,completed_at_ms:Date.now()};return;}
    selectionChanged=!force && e.selectionChanged===true;
    error=String(e).slice(0,200);value={session,document_id:null,layer_ids:[],kind:'unknown',mask:0};}
  // Throttle from read completion: if DOM work itself takes over 100ms,
  // measuring from its start would immediately launch another costly read.
  const readDone=Date.now();contextReadAt=generation===contextGeneration?readDone:0;
  const empty=listening && value?.kind==='none' && value.document_id===null;
  // A large selection cannot use the cheap ID-only check. A notification
  // invalidates this delay immediately, even during the first interval.
  const expensive=listening && (nativeSelection || value?.layer_ids?.length>4);
  // Rapid native edits can invalidate an otherwise healthy read. Publish
  // unknown as usual, then use the normal cost-based interval for a fresh
  // observation. Keep the longer backoff for host failures.
  contextInterval=Math.max(error && !selectionChanged?1000:empty?800:expensive?500:100,Math.min(1000,readDone-now));
  observation.background={selection_ms:readDone-now,interval_ms:contextInterval,completed_at_ms:readDone,error};
  if(generation!==contextGeneration)return;
  labels.observeGroups?.(error?null:value,nativeSelection?null:labels.selectionMatches);
  // Vector properties and the pattern catalog are only needed for an opened
  // layer menu. Do not continuously reread them while Photoshop is idle.
  const snapshot=layerContextSnapshot(value,Date.now());
  const {plugin_time_ms,schema,...state}=snapshot;
  const signature=JSON.stringify(state);
  if(!error && !nativeSelection && (listening || readDone<groupBurstUntil) && value?.session===session &&
     value.layer_ids?.length>0 && value.layer_ids.length<=4){
    groupObservation={session,document_id:value.document_id,layer_ids:value.layer_ids.slice(),generation,readAt:readDone,
      middle:value.layer_ids.length===1 && value.mask===15 && ['pixel','text','smart','shape-fill'].includes(value.kind),
      skipMiddle:skipMiddle && value.document_id===previous.document_id && value.layer_ids[0]===previous.layer_ids[0]};
  }
  if(force || signature!==contextSignature || readDone-contextWriteAt>=900) {
    if(await record(folder,'layer-context.json',snapshot,()=>generation===contextGeneration)===false)return;
    contextSignature=signature;contextWriteAt=Date.now();
  }
  return snapshot;
}
async function metadata() {
  if (!pluginManifest) {
    try {
      const folder = await uxp.storage.localFileSystem.getPluginFolder();
      pluginManifest = JSON.parse(await (await folder.getEntry('manifest.json')).read());
    } catch (_) { return {plugin_name: 'unavailable', command_label: 'unavailable'}; }
  }
  return {plugin_name: pluginManifest.name, command_label: pluginManifest.entrypoints[0].label.default};
}
function optional(read) {
  try { const value = read(); return value == null ? 'unavailable' : String(value); }
  catch (_) { return 'unavailable'; }
}
async function saveProof(request,doc) {
  const fs=uxp.storage.localFileSystem,folder=await fs.getDataFolder();
  const entry=await folder.createFile('text-proof-'+request.id+'.png',{overwrite:false});
  try{
    const {constants}=require('photoshop');
    const thumbnail=request.operation==='inspect' && (request.dimension_canvas || request.text_canvas || request.arrangement_canvas);
    await doc.saveAs.png(entry,{method:constants.PNGMethod.QUICK,compression:thumbnail?0:1,interlaced:false},true);
  }catch(e){await entry.delete();throw e;}
  setTimeout(async()=>{try{await entry.delete();}catch(_){}},60000);
}
async function record(folder, name, value, stillCurrent=null) {
  const file = await folder.createFile(name, {overwrite: true});
  if(stillCurrent && !stillCurrent())return false;
  await file.write(JSON.stringify(value));
}
// A reader can transiently hold the file open on Windows. Retry publishing
// the same terminal result only, never dispatch the canvas request again.
async function canvasResult(folder,name,value) {
  for(let attempt=0;;attempt++){
    try{return await record(folder,name,value);}
    catch(error){
      if(attempt===3)throw error;
      await new Promise(resolve=>setTimeout(resolve,20*(attempt+1)));
    }
  }
}
// Only for sequential, plugin-owned outputs within one request.
// A failed publication must still reach the caller. Never retry it here.
function requestWriter(folder,name,reuse) {
  if(!reuse)return value=>record(folder,name,value);
  let entry=null;
  return async value=>{
    if(!entry)entry=await folder.createFile(name,{overwrite:true});
    try {await entry.write(JSON.stringify(value));}
    catch(error){entry=null;throw error;}
  };
}
function currentFileReader(folder,name,fast,stats=null,counter='menu_path_reads') {
  // The backend atomically replaces the input. Resolve the current path for
  // every read. A host without path support falls back for this request only.
  let reader=fast && commandFS;
  return async()=>{
    if(reader){
      try {
        const raw=await reader.readFile('plugin-data:/'+name,{encoding:'utf-8'});
        if(typeof raw==='string'){
          if(stats)stats[counter]++;
          return raw;
        }
      } catch(_) {}
      const raw=await (await folder.getEntry(name)).read();
      reader=null;
      return raw;
    }
    return (await folder.getEntry(name)).read();
  };
}
// The three observer mailboxes are replaced atomically. On PS 24.0.1
// avoid constructing a new UXP File on every poll of an existing mailbox.
// Discover a missing mailbox via the ordinary entry API as before. A path
// failure falls back in the same tick, independently for each mailbox.
const observerReaders=new Map();
async function observerText(folder,name){
  const reader=observerReaders.get(name);
  if(reader)return reader();
  const text=await (await folder.getEntry(name)).read();
  if(hostVersion==='24.0.1' && commandFS)
    observerReaders.set(name,currentFileReader(folder,name,true,activity,'observer_path_reads'));
  return text;
}
async function readHeartbeat(folder) {
  return publishHeartbeat(folder,'read-progress',5000,{read_only_work:true});
}
// This loopback endpoint never supplies commands or receives document data.
// A failed connection (including older hosts) keeps the original file cadence.
let wakeSocket=null,wakeChannel='',wakeRetryAt=0,wakePending=false,menuWakePending=false;
let wakeReliableUntil=0,lastCommandPoll=0;
// On this host the Automation plug-in signals the same authenticated
// reader as the socket. The marker is valid only in this UXP session.
let sdkChallenge=0,sdkSignals=0;
function connectSdkWake(){
  if(hostVersion!=='24.0.1')return;
  try{
    const messaging=require('photoshop').messaging;
    if(!messaging?.addSDKMessagingListener)return;
    const challenge=1+Math.floor(Math.random()*0x7ffffffe);
    messaging.addSDKMessagingListener(event=>{
      if(!['151500pxTextFilterReply','151500px Filter Bridge Reply'].includes(event?.pluginId))return;
      const msg=event.message;
      if(msg?.textFilterProbeChallenge!==challenge)return;
      if(msg.textFilterProbeStage===5){
        wakePending=true;
        activity.command_wakes++;
        wakeReliableUntil=Date.now()+30000;
      }else if(msg.textFilterProbeStage===6){
        menuWakePending=true;
        activity.menu_wakes++;
      }else return;
      sdkSignals++;
      drainWake();
    });
    sdkChallenge=challenge;
  }catch(_){}
}
function connectWake(now){
  if(wakeSocket || now<wakeRetryAt || typeof WebSocket!=='function')return;
  wakeRetryAt=now+10000;
  try{
    const socket=new WebSocket('ws://localhost:15151/uxp-wake');
    wakeSocket=socket;
    function disconnected(){
      if(socket!==wakeSocket)return;
      wakeSocket=null;wakeChannel='';wakeReliableUntil=0;lastHeartbeat=0;
      wakeRetryAt=Date.now()+5000;
    }
    socket.onclose=disconnected;
    socket.onerror=()=>{disconnected();try{socket.close();}catch(_){}};
    socket.onmessage=event=>{
      if(socket!==wakeSocket)return;
      if(!wakeChannel){
        if(typeof event.data!=='string' || !/^[a-f0-9]{32}$/.test(event.data))return;
        wakeChannel=event.data;
        lastHeartbeat=0;
        return;
      }
      if(event.data==='!'){
        wakePending=true;
        wakeReliableUntil=Date.now()+30000;
        activity.command_wakes++;
      }else if(event.data==='?'){
        menuWakePending=true;
        activity.menu_wakes++;
      }else return;
      drainWake();
    };
  }catch(error){
    // Older UXP rejects explicit local endpoints synchronously. Retrying a
    // manifest denial on every heartbeat only wastes Photoshop main time.
    if(/permission denied|manifest entry not found/i.test(String(error)))wakeRetryAt=Infinity;
  }
}
function drainWake(){
  if(running || completionRunning || !wakePending && !menuWakePending)return;
  const command=wakePending;
  if(command)wakePending=false;
  else {menuWakePending=false;observerDue=true;}
  return probe(command?'command-wake':'menu-wake');
}
async function publishHeartbeat(folder,reason,interval=5000,extra={}) {
  // A local CSS media value covers hosts which omit preference notifications.
  if(reason==='js-alive' || !interfaceThemeProbe)localInterfaceTheme();
  const now=Date.now();
  if(!heartbeatValue || heartbeatWriting || now-lastHeartbeat<interval)return;
  // Only a live JS checkpoint can renew transport liveness. No host getters,
  // and no retimestamping of layer snapshots or metadata: their original
  // timestamps remain separate. A synchronous host call blocking JS cannot
  // renew this lease; an asynchronous wait says nothing about host completion.
  heartbeatWriting=true;
  const previewOwner=extra.phase==='preview'?activeExecution:null;
  try {
    await record(folder,'probe-last.json',{...heartbeatValue,...extra,reason,
      ...(sdkChallenge?{sdk_wake:sdkChallenge,sdk_signals:sdkSignals}:{}),
      ...(wakeChannel?{wake_channel:wakeChannel}:{}),command_path_read:!!commandFS,
      sequence:++sequence,plugin_time_ms:now,layer_observation:observation,
      layer_preview_available:typeof require('photoshop').imaging?.getPixels==='function',
      layer_thumbnail_available:false,
      layer_thumbnail_engine:'disabled',
      shape_clipboard_available:labels.paintClipboardAvailable?.()===true});
    // A pulse started in a preview can finish after its terminal receipt.
    // Preserve the pending refresh in that case, including on a session handoff.
    lastHeartbeat=previewOwner && previewOwner!==activeExecution?0:now;
  } finally {heartbeatWriting=false;}
}
async function refreshMetadata(folder,checkpoint) {
  const started=Date.now();
  if(metadataReadAt && started-metadataReadAt<5000)return;
  // This work may await Photoshop, so only start it after interactive reads.
  // Unfinished host calls remain awaited; checkpoints skip the remaining work.
  metadataReadAt=started;
  try {
    await checkpoint();
    // Startup reads stay cached; theme changes arrive in the existing set event.
    if(!interfacePreferencesValue?.ui_preferences_complete)
      interfacePreferencesValue=await labels.interfacePreferences(checkpoint,true);
    if(interfaceTheme)interfacePreferencesValue={...interfacePreferencesValue,ui_theme:interfaceTheme};
    await checkpoint();
    const documents=app.documents;
    await checkpoint();
    const count=documents.length;
    await checkpoint();
    let name=null;
    if(count){const document=app.activeDocument;await checkpoint();name=document.title;}
    await checkpoint();
    const toolPatterns=count && labels.toolPatterns?await labels.toolPatterns():[];
    await checkpoint();
    const done=Date.now();
    heartbeatValue={...heartbeatValue,...interfacePreferencesValue,tool_patterns:toolPatterns,document_count:count,document_name:name,
      metadata_time_ms:done,metadata_started_at_ms:started,metadata_phase:'ready',metadata_error:''};
    observation.metadata={elapsed_ms:done-started,completed_at_ms:done};
    await publishHeartbeat(folder,'heartbeat',0);
  } catch(error) {
    observation.metadata={elapsed_ms:Date.now()-started,completed_at_ms:Date.now(),
      ...(error.menuReadInterrupted?{interrupted:error.reason}:{error:String(error).slice(0,200)})};
    if(error.menuReadInterrupted){metadataReadAt=0;return;}
    heartbeatValue={...heartbeatValue,metadata_phase:'failed',metadata_error:String(error).slice(0,200)};
  }
}
// Only the backend writes the wake token, after publishing one of the three
// independent read requests. A token has no authority: each reader still
// validates its own packet. In-place updates let us reuse this one file
// handle, never the atomically replaced command or request entries.
let observerFile=null,observerToken='',observerCheck=null,observerDue=true,lastScan=0;
async function openObserverFile(folder){
  try{return await folder.getEntry('observer-wake.txt');}
  catch(_){
    // Never replace a backend wake racing startup. If unavailable, each
    // regular tick does the original scan, including pending IME receipts.
    const file=await folder.createFile('observer-wake.txt',{overwrite:false});
    await file.write('0000000000000000');
    return file;
  }
}
function checkObservers(folder) {
  if(observerCheck)return observerCheck;
  observerCheck=(async()=>{
    let value='';
    try {
      if(!observerFile)observerFile=await openObserverFile(folder);
      value=await observerFile.read();
    }catch(_){observerFile=null;}
    const now=Date.now();
    if(value && value===observerToken && now>=lastScan && now-lastScan<96)return;
    observerToken=typeof value==='string' && value.length===16?value:'';
    lastScan=now;
    activity.observer_scans++;
    observerDue=true;
    inputTool(folder).catch(error=>{
      observerToken=''; // Retry publication of the retained receipt next tick.
      console.log('Input tool observation unavailable',String(error));
    });
  })().finally(()=>{observerCheck=null;});
  return observerCheck;
}
async function probe(reason) {
  if (running) {
    if(reason==='poll' && Date.now()<groupBurstUntil)groupPollMissed=true;
    return;
  }
  running = true;
  groupPollMissed=false;
  try {
    const folder = heartbeatFolder || await uxp.storage.localFileSystem.getDataFolder();
    heartbeatFolder=folder;
    if(pendingResponse) {await finishResponse(folder,pendingResponse);return;}
    const now = Date.now();
    if (!heartbeatValue) {
      heartbeatValue={
        ...await metadata(),
        probe_version: probeVersion, session, transport: 'plugin-data-files',
        gradient_map_commit_available:gradientMapCommitAvailable,
        scoped_text_lists: true,
        photoshop_version: hostVersion,
        extended_label_colors:labels.extendedLabelColors,
        uxp_version: optional(() => uxp.versions.uxp),
        document_redraw_available:officialRedraw,
        native_gradient_view_available:nativeGradientView,
        legacy_preview_available:legacyPreview,
        plugin_id: 'com.15100px.menu.offline-probe',
        metadata_time_ms:0,metadata_phase:'pending',phase:'ready'
      };
    }
    // Transport publication performs local I/O only, never Photoshop getters.
    if(reason!=='group-followup' && reason!=='command-wake')await publishHeartbeat(folder,reason==='poll'?'heartbeat':reason);
    // A chord may follow Caps after its menu request was published. Service
    // the accepted command before optional menu/color reads; capture's short
    // quiet period also protects the following fixed-target write.
    let commandYielded=false;
    async function idleCheckpoint() {
        await readHeartbeat(folder);
        let menu;
        const command=await readCommand(folder);
        try {menu=JSON.parse(await observerText(folder,'menu-context-request.json'));}catch(_){}
        const pendingCommand=command && command.expires_at_ms>=Date.now();
        const pendingMenu=menuReadPending(menu,Date.now());
        if(pendingCommand || pendingMenu){
          if(pendingCommand)commandYielded=true;
          const error=Error('Background read yielded');error.menuReadInterrupted=true;error.reason=pendingCommand?'command':'menu';throw error;
        }
    }
    async function idleRead() {
      if(now-lastWorkAt<80)return;
      if(observerCheck)await observerCheck;
      if(observerDue || deferredMenuShape){
        observerDue=false;
        if(await refreshMenuContext(folder,now,()=>{commandYielded=true;})){
          observerDue=true;
          return;
        }
        if(await refreshLayerSearch(folder,now,idleCheckpoint))return;
      }
      // Photoshop 24 serializes background descriptor reads with zoom redraw.
      // Keep explicit Caps reads above responsive and defer only idle polling.
      if((now<gradientNavigationUntil || now<canvasBusyUntil) && !completionContext)return;
      if(await updateLayerContext(folder,now,false,null,idleCheckpoint))completionContext=null;
      if(!commandYielded && !groupPollMissed)await refreshMetadata(folder,idleCheckpoint);
    }
    // Keep observer, menu and selection deadlines independent of command I/O.
    // Slow the watchdog only after an actual notice, never on connect alone.
    const watchdog=reason==='poll' && now<wakeReliableUntil && now>=lastCommandPoll && now-lastCommandPoll<64;
    if(!watchdog)lastCommandPoll=now;
    let request=watchdog?null:await readCommand(folder);
    if(!request){
      if((reason==='group-followup' || reason==='command-wake') && !groupPollMissed)return;
      await idleRead();
      // A tick can arrive during an idle host call. Check the mailbox
      // once on return rather than waiting through another 16 ms interval.
      if(!commandYielded && !groupPollMissed)return;
      request=await readCommand(folder);
      if(!request)return;
    }
    const modifying=['set_label','new_document'].includes(request.operation);
    const smartCopy=request.clipboard_smart_copy!==undefined,smartPaste=request.command===smartPasteCommand;
    const clipboardPickedAt=smartCopy||smartPaste?Date.now():null;
    const textReceipt=request.session===session && /^[0-9a-f]{32}$/.test(request.id) &&
      request.operation==='inspect' && request.text_inspect===true && request.text_fast===true && request.text_read_receipt===true
      ?'text-read-'+request.id+'-response.json':null;
    const canvasReceipt=request.session===session && /^[0-9a-f]{32}$/.test(request.id) &&
      request.operation==='inspect' && (request.dimension_canvas || request.text_canvas) && request.dimension_receipt===true
      ?'dimension-'+request.id:null;
    if(modifying) {
      // A durable accepted/final receipt survives plugin reload. Its presence
      // consumes this ID even if no final result could be recorded.
      try {await folder.getEntry('result-'+request.id+'.json');seen.add(request.id);return;}
      catch(_){}
    }
    if(request.expires_at_ms<Date.now()) {
      const dimensionRead=request.operation==='inspect' && request.session===session &&
        /^[0-9a-f]{32}$/.test(request.id) && (request.dimension_inspect===true || !!request.dimension_canvas);
      if(textReceipt || smartCopy || dimensionRead || canvasReceipt){
        const rejected={schema:1,session,id:request.id,probe_version:probeVersion,operation:request.operation,
          phase:'failed',error:dimensionRead?'标注读取开始前已过期，请重新读取画布':canvasReceipt?'画布读取开始前已过期，请重新读取画布':
            smartCopy?'复制开始前已过期':'文字读取开始前已过期，请重新读取文字',
          not_executed:true,completed_at_ms:Date.now()};
        if(canvasReceipt)await canvasResult(folder,canvasReceipt+'-response.json',rejected);
        else await record(folder,textReceipt||'probe-response.json',rejected);
        seen.add(request.id);lastRequest=request.id;return;
      }
      if(!modifying){await idleRead();return;}
      // A valid, unseen request can expire behind a slow read. Give its
      // original identity a durable rejection instead of silently dropping it
      // and making the caller wait forever for an outcome. Existing accepted
      // records above, other sessions and malformed packets are never changed.
      seen.add(request.id);
      const rejected={schema:1,session,id:request.id,probe_version:probeVersion,operation:request.operation,
        phase:'failed',error:'请求在执行前已过期；未修改 Photoshop',not_executed:true,result_unknown:false,completed_at_ms:Date.now()};
      pendingResponse=rejected;await finishResponse(folder,rejected);
      lastRequest=request.id;return;
    }
    seen.add(request.id); // Consume before any write; never retry after an uncertain response.
    const response = {schema:1,session,id: request.id, probe_version: probeVersion, operation: request.operation,
      transport: 'plugin-data-files',
      completed_at_ms: Date.now(), phase: 'completed'};
    const timingStarted=Date.now(),timings={};
    if(request.command==='collapseGroups'){
      timings.wake=reason==='command-wake'?1:0;
      timings.dispatch_ms=timingStarted-now;
      timings.request_age_ms=timingStarted-(request.expires_at_ms-5000);
    }
    // One file entry for this shortcut invocation only. Await each of the
    // three writes separately. A failed terminal write leaves pendingResponse
    // intact so the next poll reopens the file without repeating the action.
    const groupFile=request.operation==='set_label' && request.command==='collapseGroups' && request.capture_current===true
      ?await folder.createFile('result-'+request.id+'.json',{overwrite:true}):null;
    if(modifying)await writeResult(folder,{...response,phase:'accepted'},groupFile);
    timings.accept_ms=Date.now()-timingStarted;
    const operationStarted=Date.now();
    if(modifying) {
      activeExecution={folder,id:request.id,operation:request.operation,command:request.command,
        stage:'accepted',stageAt:Date.now(),seq:0,trace:request.preview_trace===true};
      await executionStage('dispatch');
    }
    let progressSerial=0,progressLast='',progressAt=0,progressFrame=0,progressRestoring=false;
    const gradientFrames=request.operation==='set_label' && request.command==='shape.preview' &&
      !request.paint?.mask && (request.paint?.fill?.kind==='gradient' || request.paint?.stroke?.kind==='gradient');
    const overlayFrames=gradientFrames && Number.isSafeInteger(request.effect_index) && !request.gradient_view_v1;
    const combinedReceipt=overlayFrames && request.effect_progress_v1===true && !request.preview_trace;
    const writeProgress=requestWriter(folder,'preview-progress-'+request.id+'.json',gradientFrames);
    function progressStage(name){
      if(name.includes('rollback')){progressRestoring=true;return name.startsWith('verify')?'restore-verify':'restore';}
      if(name==='redraw-native')return progressRestoring?'restore-redraw':'redraw';
      // An overlay may still lose its target while the last stage yields.
      // Only applied() can announce that frame after the final guards.
      if(name==='publish-frame')return overlayFrames?null:'ready';
      if(name==='commit-history')return 'commit';
      if(name.startsWith('write'))return 'write';
      if(name.startsWith('verify') || name==='validate-frame')return progressRestoring?'restore-verify':'verify';
      if(name==='capture-target' || name==='enter-modal')return 'prepare';
      return null;
    }
    async function previewProgress(stage,done=0,total=0,frame,receipt=null){
      if(Number.isSafeInteger(frame))progressFrame=frame;
      if(progressRestoring && stage==='verify')stage='restore-verify';
      if(progressRestoring && stage==='redraw')stage='restore-redraw';
      if(stage==='restore')progressRestoring=true;
      // The paired frame receipt already reports the verified write. Do
      // not serialize two extra progress files ahead of each live update.
      if(request.gradient_view_v1 && !progressRestoring && ['verify','write','prepare','ready'].includes(stage))return;
      const now=Date.now(),key=stage+':'+progressFrame;
      // The backend already reports an older ready frame as pending. Avoid
      // writing transient status files between rapid redraws. Keep the
      // actual frame receipt, ready, slow stages and recovery checkpoints.
      if(gradientFrames && !request.preview_trace && !progressRestoring &&
         progressFrame>0 && now>=progressAt && now-progressAt<120 &&
         ['verify','write','redraw'].includes(stage))return;
      if(key===progressLast && now-progressAt<100 && done!==total)return;
      progressLast=key;progressAt=now;
      const progress={id:request.id,session,token,serial:++progressSerial,stage,done,total,frame:progressFrame};
      if(receipt){
        // This write is the frame receipt, not optional display feedback.
        // Preserve its failure so the owning transaction can roll back.
        const {seq,updates,max_write_ms,redraw_completed,redraw_method,redraw_ms,frame_timing}=receipt;
        await writeProgress({...progress,phase:'preview',seq,updates,max_write_ms,
          redraw_completed,redraw_method,redraw_ms,frame_timing,plugin_time_ms:now});
      }else{
        try{await writeProgress(progress);}catch(_){}
      }
    }
    let smartPasteOptions=null,smartPasteStarted=false,knownStylePaste=false;
    try {
      if(modifying && !['layer.moveToTarget','selectAbove','selectBelow','extendAbove','extendBelow'].includes(request.command))
        moveGuard?.clear();
      if(request.stability_run && request.command!=='stability.internal')labels.stability.guard(request.stability_run);
      if(request.capture_current!==undefined) {
        if(request.capture_current!==true || request.capture_session!==session || request.operation!=='set_label' || request.target!==undefined ||
            !['selectAbove','selectBelow','extendAbove','extendBelow','copyStyle','pasteStyle','collapseGroups',smartPasteCommand].includes(request.command))throw Error('Invalid direct Caps binding');
        // A known style has only one route. Its modal preflight checks both
        // the captured target and the same clipboard locks before pasteEffects.
        if(smartPaste){
          const started=Date.now();
          knownStylePaste=labels.hasKnownStyleClipboard();
          response.clipboard_route=knownStylePaste?'known-style':'options';
          try {
            if(knownStylePaste){
              const {target,binding}=await labels.captureKnownStyleTarget();
              smartPasteOptions={target,commands:['pasteStyle']};
              response.clipboard_binding=binding;
            }else smartPasteOptions=await labels.clipboardOptions('paste',false,{preferKnownFill:true});
          }finally {timings.clipboard_bind_ms=Date.now()-started;}
          if(smartPasteOptions.route==='known-shape-fill')response.clipboard_route='known-shape-fill';
          const {commands,target}=smartPasteOptions;
          if(target?.session!==session || !Number.isSafeInteger(target.document_id) || target.document_id<=0 ||
              !Array.isArray(target.layer_ids) || !target.layer_ids.length ||
              target.layer_ids.some(id=>!Number.isSafeInteger(id)||id<=0) ||
              new Set(target.layer_ids).size!==target.layer_ids.length || !target.layer_ids.includes(target.active_layer_id) ||
              !Array.isArray(commands) || commands.some(command=>!clipboardPasteCommands.has(command)) ||
              new Set(commands).size!==commands.length)throw Error('未取得有效的粘贴目标或选项');
        }
        const groupStart=request.command==='collapseGroups'?Date.now():null;
        const captured=smartPasteOptions?smartPasteOptions.target:
          request.command==='collapseGroups'?await labels.captureGroupTarget(
            !!groupObservation && groupObservation.generation===contextGeneration && groupStart<groupBurstUntil):
          await (['selectAbove','selectBelow','extendAbove','extendBelow'].includes(request.command)?labels.captureSelection():labels.capture());
        response.captured_target=captured;
        const boundAt=Date.now();
        await writeResult(folder,{...response,phase:'accepted'},groupFile);
        if(groupStart!==null){
          timings.group_bind_ms=boundAt-groupStart;
          timings.group_bound_receipt_ms=Date.now()-boundAt;
        }
        if(smartPaste)timings.clipboard_bound_receipt_ms=Date.now()-boundAt;
        request={...request,target:captured};
      }
      if(request.external_text===true){
        if(request.operation!=='set_label'||!['text.replace','text.proof','text.split','dimension.apply'].includes(request.command))throw Error('无效的排版草稿请求');
        const raw=await(await folder.getEntry('text-object-input-'+request.id+'.json')).read();
        if(raw.length>2097152)throw Error('文字参数过大');
        const input=JSON.parse(raw);
        const key=request.command==='dimension.apply'?'dimension':'text';
        if(!['id','session','operation','token'].every(k=>input[k]===request[k])||input.params.revision!==request[key].revision)throw Error('排版草稿身份无效');
        request={...request,[key]:input.params};
      }
      if(request.operation==='inspect'&&request.layer_view_inspect===true)response.layer_view=await labels.inspectLayerView();
      else if(request.operation==='inspect'&&request.restore_tab_chrome===true)response.tab_chrome=await labels.restoreTabChrome();
      else if(request.operation==='inspect'&&request.layer_move!==undefined){
        if(!moveGuard)moveGuard=require('./src/labels-sort.js').createMoveGuard(require('photoshop'));
        response.layer_move=await moveGuard.inspect(request,labels.inspectLayerMove);
      }
      else if(request.operation==='inspect'&&request.clipboard_smart_copy!==undefined)
        response.clipboard_result=await labels.clipboardSmartCopy(request.clipboard_smart_copy,request);
      else if(request.operation==='inspect'&&request.clipboard_options!==undefined)
        response.clipboard_options=await labels.clipboardOptions(request.clipboard_options);
      else if(request.operation==='inspect'&&request.gradient_view_target!==undefined)
        response.gradient_view=await labels.inspectGradientView(request.gradient_view_target);
      else if(request.operation==='inspect'&&request.effect_gradient_target!==undefined)
        response.effect_gradient={...await labels.observeEffectGradient(request.effect_gradient_target,request.effect_stack_v1===true,request.effect_empty_v1===true,request.effect_names_v1===true,request.convert_fill_revision),
          native_preview:nativeGradientView};
      else if(request.operation==='inspect'&&request.gradient_map_target!==undefined)
        response.gradient_map=await labels.gradientMap.observe(request.gradient_map_target);
      else if(request.operation==='inspect'&&request.gradient_map_probe!==undefined)
        response.gradient_map_probe=await mapProbe().read(folder,request);
      else if(request.operation==='inspect'&&request.arrangement_inspect===true){
        response.arrangement=await labels.inspectArrangement(request.arrangement_keys);
      }
      else if(request.operation==='inspect'&&request.dimension_inspect===true){
        response.dimension=await labels.inspectDimension();
      }
      else if(request.operation==='inspect'&&(request.dimension_canvas || request.text_canvas || request.arrangement_canvas)){
        if(canvasReceipt){
          // Do not enter a modal operation until its own start record exists.
          // In particular, never hide a group after a stalled I/O crossed expiry.
          const readonly=!request.dimension_canvas?.exclude_group_id && typeof previewHost.imaging?.getPixels==='function';
          await record(folder,canvasReceipt+'-started.json',{schema:1,session,id:request.id,probe_version:probeVersion,
            operation:'inspect',phase:'started',readonly});
          if(Date.now()>request.expires_at_ms){
            response.not_executed=true;
            throw Error('画布取图开始前已过期，请重新读取');
          }
        }
        const readCanvas=request.dimension_canvas?labels.readDimensionCanvas:request.arrangement_canvas?labels.readArrangementCanvas:labels.readTextCanvas;
        response.result=await readCanvas(request,async (pixels,encoding)=>{
          const entry=await folder.createFile('text-canvas-'+request.id+(encoding==='rgb'?'.rgb':'.rgba'),{overwrite:false});
          try{await entry.write(pixels.buffer,{format:uxp.storage.formats.binary});}
          catch(error){await entry.delete();throw error;}
          setTimeout(async()=>{try{await entry.delete();}catch(_){}},60000);
        });
      }
      else if(request.operation==='inspect'&&request.text_fonts===true)response.fonts=await labels.readTextFonts();
      else if(request.operation==='inspect'&&request.text_inspect===true){
        if(textReceipt)response.text_trace={};
        response.text=await labels.readText(request.text_fast===true,response.text_trace,request.table_only===true,request.new_text===true,request.new_text_style);
      }
      else if (request.operation === 'inspect') {
        response.target = labels.documentTarget();
        response.document_count = response.target.document_ids.length;
        if(request.layer_selection===true){
          const selected=await labels.selectionContextFresh();
          response.layer_context=layerContextSnapshot(selected,Date.now());
        }
        if(request.stability_run)response.stability=await (/^24\.2(?:\.\d+)*$/.test(String(uxp.host?.version || ''))?require('photoshop').core.executeAsModal(()=>labels.stability.read(request.stability_run),{commandName:'Read isolated target',timeOut:0}):labels.stability.read(request.stability_run));
        if(request.stability_run && request.native_selection_test)response.native_selection=await labels.selectionContextNative();
        if(request.stability_run && request.native_selection_compare===true)response.native_comparison=await labels.nativeReadComparison(request.stability_run,request.native_read_order===undefined?0:request.native_read_order,request.native_read_cooperative===true?idleCheckpoint:null);
        if(request.stability_run && request.native_feedback_compare===true)response.feedback_comparison=await labels.feedbackReadComparison(request.stability_run,request.native_read_order===undefined?0:request.native_read_order,request.native_read_cooperative===true?idleCheckpoint:null);
        if(request.stability_run && request.label_inheritance_compare===true)response.label_inheritance_comparison=await labels.labelInheritanceComparison(request.stability_run,request.native_read_order===undefined?0:request.native_read_order);
        if(request.stability_run && request.style_read_compare===true)response.style_read_comparison=await labels.styleReadComparison(request.stability_run,request.native_read_order===undefined?0:request.native_read_order);
        if(request.shape_inspect){
          const selected=await labels.selectionContextFresh();
          response.shape_editor=await labels.observeShape(selected,true,null,null,request.gradient_details===true?'inspect':false);
          if(request.gradient_details===true && response.shape_editor.available && selected.layer_ids.length===1)
            response.gradient_target={session,document_id:selected.document_id,layer_ids:selected.layer_ids,active_layer_id:selected.layer_ids[0]};
        }
      }
      if (request.operation === 'capture') response.target = await labels.capture();
      if(request.operation==='set_label' && ['shape.legacy.preview','text.object'].includes(request.command)) {
        // Reserve the plugin's existing worker without entering executeAsModal.
        // While native JSX owns the host, only mailbox I/O and cached pulses run.
        const textObject=request.command==='text.object';
        let input=null;
        if(textObject){const raw=await(await folder.getEntry('text-object-input-'+request.id+'.json')).read();if(raw.length>2097152)throw Error('文字对象参数超出上限');input=JSON.parse(raw);if(!['id','session','operation','token'].every(k=>input[k]===request[k]))throw Error('文字对象参数身份无效');}
        const prepared=textObject?await labels.prepareLegacyText(request,input.params):await labels.prepareLegacyShape(request);
        if(JSON.stringify(prepared).length>(textObject?2097152:request.paint?.mask_batch?900000:60000))throw Error('执行准备数据过大');
        await record(folder,'legacy-prepared-'+request.id+'.json',{schema:1,id:request.id,session,operation:request.operation,token,phase:'prepared',prepared});
        await executionStage('legacy-native-wait');
        while(true) {
          let native=null;
          try {const raw=await(await folder.getEntry('legacy-result-'+request.id+'.json')).read();if(raw.length<=65536)native=JSON.parse(raw);}catch(_){}
          if(native?.schema===1 && native.id===request.id && native.session===session && native.operation===request.operation && native.token===token && ['completed','failed'].includes(native.phase)) {
            let exited=null;
            try{const raw=await(await folder.getEntry('legacy-exited-'+request.id+'.json')).read();if(raw.length<=4096)exited=JSON.parse(raw);}catch(_){}
            if(exited?.schema===1 && exited.exited===true && exited.id===request.id && exited.session===session && exited.operation===request.operation && exited.token===token){
              if(textObject){
                try{
                  let expected={};
                  if(native.phase==='completed' && request.object_proof!==true){
                    const raw=await(await folder.getEntry('text-object-final-'+request.id+'.json')).read();if(raw.length>4194304)throw Error('文字对象核对数据超出上限');expected=JSON.parse(raw);
                    if(!['id','session','operation','token'].every(k=>expected[k]===request[k]))throw Error('文字对象核对身份无效');
                  }
                  response.result=await labels.finishLegacyText(request,prepared,native,expected);
                }catch(error){if(native.phase==='completed')error.resultUnknown=true;throw error;}
              }else response.result=await labels.finishLegacyShape(request,prepared,native);
              break;
            }
          }
          if(Date.now()-lastHeartbeat>=1000)await publishHeartbeat(folder,'legacy-native',1000,{phase:'preview'});
          await new Promise(resolve=>setTimeout(resolve,textObject?10:40));
        }
      }
      if(smartPaste){
        if(!smartPasteOptions || Date.now()>request.expires_at_ms)throw Error('粘贴在执行前已过期');
        const {commands,target}=smartPasteOptions;
        if(commands.length===1){
          const command=commands[0];
          const deferFillFeedback=smartPasteOptions.route==='known-shape-fill' &&
            command==='shape.pasteFill' && target.layer_ids.length===1;
          smartPasteStarted=true;
          const started=Date.now();
          let outcome;
          try {outcome=await labels.setLabel({...request,command,...(knownStylePaste?{known_style_paste:true}:{})},null,deferFillFeedback);}
          finally {timings.clipboard_execute_ms=Date.now()-started;}
          if(knownStylePaste && outcome?.verified===true && outcome.count===0 && outcome.not_executed===true)
            response.result={...outcome,commands:[],executed:false};
          else {
            if(outcome?.verified!==true || outcome.count!==(outcome.cancelled===true?0:target.layer_ids.length)){
              const error=Error('粘贴回执未通过结果核验');error.resultUnknown=true;throw error;
            }
            response.result={...outcome,command,executed:true};
          }
        }else response.result={verified:true,commands,executed:false,not_executed:true};
      }else if(request.operation==='set_label' && request.command==='gradient.map'){
        response.result=await labels.gradientMap.apply(request);
        if(response.result.rollback_verified===true){
          response.phase='failed';response.error='Gradient Map changes were rolled back';response.result_unknown=false;
        }
      }else if(request.operation==='set_label' && request.command===mapWriteCommand){
        response.result=await mapProbe().write(folder,request,stage=>{
          // The existing executionPulse timer persists these in-memory markers.
          if(activeExecution?.id===request.id)markExecutionStage(stage,activeExecution.seq+1);
        });
        if(response.result.mode==='rolled-back'){
          response.phase='failed';response.error='Gradient Map diagnostic Set rejected; rollback verified';response.result_unknown=false;
        }
      }else if(request.operation==='set_label' && request.command==='layer.moveToTarget'){
        if(!moveGuard)throw Error('剪切标记已失效');
        response.result=await moveGuard.execute(request,labels.setLabel);
      }else if(request.operation==='set_label' && request.command==='gradient.effect'){
        response.result=await labels.setLabel(request,{
          reportEffectWriteMismatch:diagnostic=>{response.effect_write_diagnostic=diagnostic;}
        });
      }else if (request.operation === 'set_label' && !['shape.legacy.preview','text.object'].includes(request.command)) {
        const readFrame=currentFileReader(folder,'mask-preview-'+request.id+'.json',gradientFrames);
        // Scope the decoded control to this request. Always read the current
        // file: a renewed lease or cancellation can reuse a sequence number.
        let lastRaw=null,lastPacket=null,pulseStarted=0;
        const writeFrame=requestWriter(folder,'mask-preview-status-'+request.id+'.json',gradientFrames);
        response.result = await labels.setLabel(request,
        (request.command==='shape.preview'||request.command==='layer.frame'&&request.frame_preview===true)?{
          stage:async(name,seq)=>{await executionStage(name,seq);const stage=progressStage(name);if(stage)await previewProgress(stage,0,0,seq);},
          gradientView:request.gradient_view_v1===true && nativeGradientView,
          gradientViewPulse:request.gradient_view_pulse_v1===true && nativeGradientView,
          gradientViewExtended:request.gradient_view_extended_v1===true && nativeGradientView,
          reportEffectWriteMismatch:diagnostic=>{response.effect_write_diagnostic=diagnostic;},
          progress:previewProgress,
          read:boundedPreviewRead(async()=>{
            const now=Date.now();
            if(now-lastHeartbeat>=1000){
              if(!combinedReceipt)await publishHeartbeat(folder,'mask-preview',1000,{phase:'preview'});
              else if(!heartbeatWriting && (now<pulseStarted || now-pulseStarted>=1000)){
                // Keep the single transport writer independent of the bounded
                // control read. A blocked heartbeat must not hide cancellation
                // or be retried at drag speed. Frame and exit writes stay awaited.
                pulseStarted=now;
                publishHeartbeat(folder,'mask-preview',1000,{phase:'preview'})
                  .catch(error=>console.log('Preview pulse unavailable',String(error)));
              }
            }
            try {
              const raw=await readFrame();
              if(typeof raw!=='string' || raw.length>16384)throw Error('Invalid preview mailbox');
              if(raw===lastRaw)return lastPacket;
              const packet=JSON.parse(raw);
              if(gradientFrames && packet?.phase==='preview'){
                lastRaw=raw;lastPacket=packet;
              }
              return packet;
            } catch(error) {
              // A transient filesystem read cannot renew the preview lease.
              // Expiry rolls back; never restart or replay the operation.
              return null;
            }
          }),
          applied:async value=>{
            if(combinedReceipt)return previewProgress('ready',0,0,value.seq,value);
            await writeFrame({id:request.id,session,phase:'preview',...value,plugin_time_ms:Date.now()});
            if(overlayFrames)await previewProgress('ready',0,0,value.seq);
          }
        }:null);
      }
      if (request.operation === 'new_document') response.result = await labels.createDocument(request);
      if(request.stability_run && request.command!=='stability.internal' && request.operation==='set_label')labels.stability.accept(request.stability_run);
    } catch (error) {
      response.phase='failed';response.error=String(error);response.result_unknown=!!error.resultUnknown;
      if((request.command===mapWriteCommand || request.command==='gradient.map') && error.notExecuted===true && !response.result_unknown)
        response.not_executed=true;
      if(smartPaste && (!smartPasteStarted || error.notExecuted===true && !response.result_unknown))response.not_executed=true;
      if(request.command==='text.object' && error.legacyListRoute==='legacy-list-v1-not-executed' &&
         error.notExecuted===true && !response.result_unknown){
        response.not_executed=true;
        response.legacy_list_route=error.legacyListRoute;
      }
    }
    // This executes after the awaited modal function (including its finally)
    // returned or rejected. Content rollback can still be unknown independently.
    if(request.operation==='set_label' && ['shape.preview','layer.frame','text.proof',mapWriteCommand,'gradient.map','gradient.effect','layer.arrange'].includes(request.command))
      response.execution_exit={schema:1,engine:'uxp-modal',exited:true};
    response.completed_at_ms = Date.now();
    timings.operation_ms=Date.now()-operationStarted;
    if(request.command==='collapseGroups' && response.result?.group_timings_ms){
      Object.assign(timings,response.result.group_timings_ms);
      delete response.result.group_timings_ms;
    }
    if(clipboardPickedAt!==null){
      response.clipboard_picked_at_ms=clipboardPickedAt;
      response.timings_ms=timings;
    }
    if(modifying) {
      // Persist both terminal receipts before any deferred Photoshop refresh.
      // Without ready inline metadata, the backend fails closed to no context.
      pendingResponse=response;
      rememberCompletion(response,request);
      response.timings_ms=timings;
      await executionStage('persist-result');
      await finishResponse(folder,response,groupFile);
    }
    else if(canvasReceipt){
      response.timings_ms={operation_ms:timings.operation_ms,dispatch_age_ms:operationStarted-(request.expires_at_ms-5000)};
      await canvasResult(folder,canvasReceipt+'-response.json',response);
    }else await record(folder, textReceipt||'probe-response.json', response);
    lastRequest = request.id;
    if(['shape.preview','shape.legacy.preview'].includes(request.command))lastHeartbeat=0;
    // Capture gets a quiet period while its write follows; after modification
    // refresh the new selection on the next poll, without an extra 80ms wait.
    // Copy changes no selection. Keep the read-only grace window, so a
    // chooser hover can follow its options reply before optional idle work.
    // Allow the drag, tool restoration and first native zoom to finish.
    // An intervening view inspection must not shorten the rotation window.
    if(rotationHandoff(request,response))gradientNavigationUntil=Date.now()+3500;
    else if(response.phase==='completed' && navigationOnly(request))
      gradientNavigationUntil=Math.max(gradientNavigationUntil,Date.now()+1500);
    else if(modifying)gradientNavigationUntil=0;
    lastWorkAt=modifying?0:Date.now();
  } catch (error) {
    console.log('Offline file probe error', String(error));
  } finally { running = false;drainWake();if(heartbeatFolder)scheduleCompletionWork(heartbeatFolder); }
}
module.exports = {commands: {probe: () => probe('command')}};
connectSdkWake();
connectWake(Date.now());
probe('startup');
// These commands can leave both the active tool and history unchanged.
// Keep optional notifications separate from the selection/IME listener.
const moveInterruptions=['copyEvent','copyMerged','cut','paste','save','print','placeEvent','transform',
  'move','duplicate','show','hide','zoomIn','zoomOut','fitOnScreen','actualPixels'];
Promise.resolve().then(()=>require('photoshop').action.addNotificationListener(moveInterruptions,event=>{
  if(['zoomIn','zoomOut','fitOnScreen','actualPixels','transform','move'].includes(event))deferCanvasObservation();
  if(!moveGuard)return;
  moveGuard.event(event);
  contextGeneration++;contextReadAt=0;
})).catch(error=>console.log('Layer move notifications unavailable',String(error)));
// Coalesce a burst of host events, including synchronous batchPlay callbacks.
// The in-flight reader already checks its generation at publication.
let eventWakePending=false;
function invalidateSelection(){
  contextGeneration++;contextReadAt=0;
  if(eventWakePending || running || completionRunning)return;
  eventWakePending=true;
  Promise.resolve().then(()=>{
    eventWakePending=false;
    if(contextReadAt || running || completionRunning)return;
    activity.event_wakes++;
    return probe('poll');
  });
}
observation.notifications={state:'pending',received:0};
Promise.resolve().then(()=>require('photoshop').action.addNotificationListener(
  ['select','make','delete','set','undo','redo','open','close','toolModalStateChanged','modalStateChanged'],(event,descriptor)=>{
    moveGuard?.event(event,descriptor);
    labels.groupEvent?.(event,descriptor);
    if(event==='toolModalStateChanged' || event==='modalStateChanged') {
      deferCanvasObservation();
      const stamp=Date.now(),observationID=++inputToolObservationSequence;
      const active=(async()=>require('photoshop').core.getActiveTool())();
      active.then(tool=>tool && publishInputToolState(tool,stamp,observationID,true))
        .catch(error=>console.log('Modal tool observation unavailable',String(error)));
      inputToolEvent(event,descriptor,active).catch(error=>console.log('Input tool event unavailable',String(error)));
      return;
    }
    if(event==='set') {
      const now=Date.now();
      if(lastSetAt && now>=lastSetAt && now-lastSetAt<160)deferCanvasObservation();
      lastSetAt=now;
      const raw=descriptor?.to?.kuiBrightnessLevel;
      const theme={kPanelBrightnessOriginal:'light',kPanelBrightnessLightGray:'light-gray',
        kPanelBrightnessMediumGray:'dark-gray',kPanelBrightnessDarkGray:'dark'}[typeof raw==='string'?raw:raw?._value];
      if(typeof theme==='string') {
        interfaceTheme=theme;
        if(interfacePreferencesValue)interfacePreferencesValue={...interfacePreferencesValue,ui_theme:theme};
        if(heartbeatValue)heartbeatValue={...heartbeatValue,ui_theme:theme};
        lastHeartbeat=0;
      }
    }
    if(event==='open'||event==='close')metadataReadAt=0;
    if(event!=='set'){canvasBusyUntil=0;lastSetAt=0;}
    invalidateSelection();
    observation.notifications={...observation.notifications,received:observation.notifications.received+1,
      last_event:event,last_event_at_ms:Date.now()};
  })).then(()=>{observation.notifications.state='ready';},error=>{
    observation.notifications.state='failed';observation.notifications.error=String(error).slice(0,200);
    console.log('Selection notifications unavailable',String(error));
  });
// PS 24 can deliver the nominal 16 ms poll a frame late. Between polls
// during a verified group burst, check just the command file once. Never
// run two readers, spin while idle, or pay for another menu/metadata scan.
let groupWakePending=false,lastPollAt=0;
setInterval(() => {
  lastPollAt=Date.now();
  if(!groupWakePending && lastPollAt>=wakeReliableUntil && lastPollAt<groupWakeUntil){
    groupWakePending=true;
    setTimeout(()=>{
      groupWakePending=false;
      const now=Date.now();
      if(now>=groupWakeUntil || now-lastPollAt<7 || completionBusy() || completionRunning)return;
      return probe('group-followup');
    },8);
  }
  if(heartbeatFolder)checkObservers(heartbeatFolder);
  return probe('poll');
}, 16);
// Tool selection has no action notification; a low-rate read catches it before
// the next canvas click. Only a changed classID/isModal is written.
let periodicToolRead=false,toolPollDue=false;
setInterval(async () => {
  if(!heartbeatFolder)return;
  if(periodicToolRead){toolPollDue=true;return;}
  periodicToolRead=true;
  try {
    do {
      toolPollDue=false;
      await publishInputToolState();
    } while(toolPollDue);
  }
  catch(error){console.log('Input tool state unavailable',String(error));}
  finally {periodicToolRead=false;}
}, 250);
setInterval(executionPulse,1000);
// A pending asynchronous Photoshop call leaves JS responsive. Renew only the
// transport lease; metadata, selection and original execution evidence keep
// their own timestamps and ownership. No second host request is dispatched.
setInterval(()=>{connectWake(Date.now());if(heartbeatFolder)publishHeartbeat(heartbeatFolder,'js-alive').catch(error=>console.log('Transport pulse unavailable',String(error)));},1500);
