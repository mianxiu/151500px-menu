function implicitShapeStroke(raw) {
  if(!raw)return true;
  const width=raw.strokeStyleLineWidth;
  return raw._obj==='strokeStyle' && raw.strokeEnabled!==true && raw.fillEnabled!==false &&
    (!width || ['pixelsUnit','pointsUnit'].includes(width._unit) && Math.abs(width._value-1)<=.01);
}

// Full layer reads include empty shadow slots. Serializing their default
// contour through batchPlay can change its name. Leave only absent, disabled
// singleton slots to Photoshop. Existing styles, including hidden styles, remain protected.
function effectPayload(fx){
    const payload={...fx,_obj:'layerEffects'};
    for(const key of ['innerShadowMulti','dropShadowMulti','solidFillMulti','frameFXMulti']){
        const list=fx[key],slot=list?.[0];
        if(!Array.isArray(list)||list.length!==1||slot?.enabled!==false||slot.present!==false)continue;
        if(key==='innerShadowMulti'||key==='dropShadowMulti'){
            const curve=slot?.transferSpec;
            if(['Linear','线性','$$/Contours/Defaults/Linear=Linear','$$$/Contours/Defaults/Linear=Linear'].includes(curve?.name)&&Object.keys(curve).every(k=>k==='_obj'||k==='name'))delete payload[key];
        }else delete payload[key];
    }
    return payload;
}

function sameDescriptor(left,right) {
  if(left===right)return true;
  if(!left || !right || typeof left!=='object' || typeof right!=='object' || Array.isArray(left)!==Array.isArray(right))return false;
  const keys=Object.keys(left);
  return keys.length===Object.keys(right).length && keys.every(key=>Object.prototype.hasOwnProperty.call(right,key) && sameDescriptor(left[key],right[key]));
}

const documentLayerCount=doc=>({_obj:'get',_target:[{_ref:'property',_property:'numberOfLayers'},
  {_ref:'document',_id:doc}],_options:{dialogOptions:'dontDisplay'}});

function layerEffectQueries(doc,ids,includeVectorMask,includePosition,includePaint,extraFields) {
  const fields=includeVectorMask?['layerID','layerEffects','hasVectorMask','AGMStrokeStyleInfo']:['layerID','layerEffects'];
  if(includePosition)fields.push('itemIndex','parentLayerID');
  if(includePaint)fields.push('adjustment','parentLayerID','layerLocking','background');
  fields.push(...extraFields);
  return ids.map(id=>({_obj:'multiGet',
    _target:{_ref:[{_ref:'layer',_id:id},{_ref:'document',_id:doc.id}]},
    extendedReference:[fields],
    options:{failOnMissingProperty:false,failOnMissingElement:true},_options:{dialogOptions:'dontDisplay'}}));
}

function checkedLayerEffects(values,ids) {
  if(!Array.isArray(values) || values.length!==ids.length || values.some((v,i)=>!v || v._obj==='error' || v.layerID!==ids[i] ||
      v.layerEffects!==undefined && (!v.layerEffects || typeof v.layerEffects!=='object' || Array.isArray(v.layerEffects))))
    throw Error('Layer style readback unavailable or target changed');
  return values;
}

async function readLayerEffects(ps,doc,ids,includeVectorMask=false,includePosition=false,includePaint=false,extraFields=[],onRoute=null,previewRead=false) {
  // A single bounded property query in a suspended preview can run in
  // this dispatch. Keep larger reads and the full-layer fallback async.
  const options=previewRead && ids.length===1?{synchronousExecution:true}:{};
  let values,route='multiGet';
  try {values=await ps.action.batchPlay(layerEffectQueries(doc,ids,includeVectorMask,includePosition,includePaint,extraFields),options);}
  catch(_) {} // Read-only compatibility fallback; no modifying command is retried.
  if(!values || Array.isArray(values) && values.some(v=>v?._obj==='error')){
    route='get-layer';
    values=await ps.action.batchPlay(ids.map(id=>({_obj:'get',
      _target:[{_ref:'layer',_id:id},{_ref:'document',_id:doc.id}],_options:{dialogOptions:'dontDisplay'}})),{});
  }
  checkedLayerEffects(values,ids);
  if(onRoute)onRoute(route);
  return values;
}

// A test owns one document in this plugin session. No name-based recovery,
// arbitrary scripts, original-document edits, or automatic cleanup after failure.
function createStabilityFixture(ps,session,capture,documentTarget) {
  let owner=null;
  const equal=(a,b)=>JSON.stringify(a)===JSON.stringify(b);
  function stamp(doc){return {id:doc.id,history:doc.activeHistoryState.id,
    selected:Array.from(doc.activeLayers,x=>x.id).sort((a,b)=>a-b)};}
  function originals(){return Array.from(ps.app.documents).filter(d=>!owner || d.id!==owner.document_id).map(stamp).sort((a,b)=>a.id-b.id);}
  function guard(run) {
    if(!owner || owner.run!==run || owner.session!==session)throw Error('Test ownership unavailable; no cleanup or replay');
    if(!ps.app.documents.length || ps.app.activeDocument.id!==owner.document_id)throw Error('Test document changed; stopped');
    if(!equal(originals(),owner.originals))throw Error('Original documents changed; stopped');
    if(!equal(stamp(ps.app.activeDocument),owner.expected))throw Error('Test selection/history changed; stopped');
    return ps.app.activeDocument;
  }
  async function read(run) {
    const doc=guard(run),target=await capture();guard(run);
    return {target,history_id:doc.activeHistoryState.id,layer_count:doc.layers.length,shape_id:owner.shape_id};
  }
  function accept(run) {
    if(!owner || owner.run!==run || !ps.app.documents.length || ps.app.activeDocument.id!==owner.document_id || !equal(originals(),owner.originals))
      throw Error('Test target changed after operation');
    owner.expected=stamp(ps.app.activeDocument);
  }
  async function batch(commands) {
    const result=await ps.action.batchPlay(commands,{});
    if(result.length!==commands.length || result.some(x=>!x || x._obj==='error'))throw Error('Test fixture operation rejected');
    return result;
  }
  async function execute(request,perform) {
    const run=request.stability_run,step=request.test_step;
    if(typeof run!=='string' || !/^[a-f0-9]{32}$/.test(run))throw Error('Invalid test identity');
    const fixtureCount=request.test_layers===undefined?5:request.test_layers;
    if(step==='fixture' && ![4,5,100,300].includes(fixtureCount))throw Error('Invalid bounded fixture size');
    if(step==='fixture' && request.test_background!==undefined && typeof request.test_background!=='boolean')throw Error('Invalid fixture background');
    if(step==='fixture' && request.test_effects!==undefined && typeof request.test_effects!=='boolean')throw Error('Invalid fixture effects');
    if(step==='fixture')return ps.core.executeAsModal(async context=>{
      if(owner && !Array.from(ps.app.documents).some(d=>d.id===owner.document_id) && equal(originals(),owner.originals))owner=null;
      if(owner)throw Error('An owned test document is still retained');
      if(context.isCancelled || Date.now()>request.expires_at_ms || !equal(documentTarget(),request.target))throw Error('Test document set changed');
      const saved=originals(),active=request.target.active_document_id;
      let doc;
      try {doc=await ps.app.createDocument({name:'151500px-menu Test '+run.slice(0,8),width:128,height:128,resolution:72,mode:'RGBColorMode',fill:request.test_background===true?'white':'transparent'});}
      catch(error){if(!equal(documentTarget(),request.target))error.resultUnknown=true;throw error;}
      if(!doc || !Number.isInteger(doc.id) || request.target.document_ids.includes(doc.id)){
        const error=Error('Test creation outcome unknown');error.resultUnknown=true;throw error;
      }
      owner={run,session,document_id:doc.id,originals:saved,original_active:active,expected:stamp(doc)};
      await batch([{_obj:'make',_target:[{_ref:'contentLayer'}],using:{_obj:'contentLayer',
        type:{_obj:'solidColorLayer',color:{_obj:'RGBColor',red:40,grain:90,blue:150}},
        shape:{_obj:'rectangle',top:{_unit:'pixelsUnit',_value:8},left:{_unit:'pixelsUnit',_value:8},
          bottom:{_unit:'pixelsUnit',_value:80},right:{_unit:'pixelsUnit',_value:80}}},_options:{dialogOptions:'dontDisplay'}}]);
      owner.shape_id=doc.activeLayers[0].id;
      owner.expected=stamp(doc);
      // A first content layer can replace the transparent starter layer.
      // Keep the historical default's three makes; explicit scale fixtures
      // instead fill to their requested REAL count on this host.
      const extra=request.test_layers===undefined?3:fixtureCount-doc.layers.length;
      if(extra<0 || extra>299)throw Error('Unexpected isolated fixture layer count');
      for(let i=0;i<extra;i++){
        if(context.isCancelled || ps.app.activeDocument.id!==owner.document_id)throw Error('Test creation cancelled or target changed');
        await batch([{_obj:'make',_target:[{_ref:'layer'}],_options:{dialogOptions:'dontDisplay'}}]);
        owner.expected=stamp(doc);
      }
      await batch([{_obj:'select',_target:[{_ref:'layer',_id:owner.shape_id}],makeVisible:false,_options:{dialogOptions:'dontDisplay'}}]);
      if(request.test_effects===true)await batch([{_obj:'set',_target:[{_ref:'property',_property:'layerEffects'},
        {_ref:'layer',_id:owner.shape_id},{_ref:'document',_id:doc.id}],to:{_obj:'layerEffects',scale:{_unit:'percentUnit',_value:100},
          frameFX:{_obj:'frameFX',enabled:true,style:{_enum:'frameStyle',_value:'outsetFrame'},paintType:{_enum:'frameFill',_value:'solidColor'},
            mode:{_enum:'blendMode',_value:'normal'},opacity:{_unit:'percentUnit',_value:100},size:{_unit:'pixelsUnit',_value:3},
            color:{_obj:'RGBColor',red:220,grain:40,blue:80}}},_options:{dialogOptions:'dontDisplay'}}]);
      accept(run);return {verified:true,...await read(run)};
    },{commandName:'Menu isolated test fixture',timeOut:0});
    guard(run);
    if(['label','layer.new','layer.group'].includes(step)) {
      const target=(await read(run)).target;
      const result=await perform({...request,command:step,target,...(step==='label'?{color:request.test_color}: {})});
      accept(run);return {...result,...await read(run)};
    }
    if(!['select-shape','select-many','select-root','lock-target','undo','finish'].includes(step))throw Error('Unknown test step');
    return ps.core.executeAsModal(async context=>{
      const doc=guard(run);
      if(context.isCancelled || Date.now()>request.expires_at_ms)throw Error('Test cancelled or expired');
      if(step==='finish') {
        const original=owner.original_active;
        await doc.closeWithoutSaving();
        owner=null;
        if(original!==null) {
          const target=Array.from(ps.app.documents).find(d=>d.id===original);
          if(!target)throw Error('Original document no longer available');
          ps.app.activeDocument=target;
        }
        return {verified:true,closed_owned_document:true,original_active_restored:true};
      }
      if(step==='select-shape')await batch([{_obj:'select',_target:[{_ref:'layer',_id:owner.shape_id}],makeVisible:false,_options:{dialogOptions:'dontDisplay'}}]);
      if(step==='select-root'){
        const index=request.test_index,count=doc.layers.length;
        if(count>300 || !Number.isInteger(index) || index<0 || index>=count)throw Error('Invalid bounded root selection');
        await batch([{_obj:'select',_target:[{_ref:'layer',_id:doc.layers[index].id}],makeVisible:false,_options:{dialogOptions:'dontDisplay'}}]);
      }
      if(step==='lock-target'){
        if(!['none','all','position'].includes(request.test_lock) || doc.activeLayers.length!==1)throw Error('Invalid test lock');
        const layer=doc.activeLayers[0];layer.allLocked=false;layer.positionLocked=false;
        if(request.test_lock==='all')layer.allLocked=true;
        if(request.test_lock==='position')layer.positionLocked=true;
      }
      if(step==='select-many') {
        const ids=Array.from(doc.layers).slice(0,32).map(l=>l.id);
        for(let i=0;i<ids.length;i++)await batch([{_obj:'select',_target:[{_ref:'layer',_id:ids[i]}],makeVisible:false,
          ...(i?{selectionModifier:{_enum:'selectionModifierType',_value:'addToSelection'}}:{}),_options:{dialogOptions:'dontDisplay'}}]);
      }
      if(step==='undo') {
        const states=Array.from(doc.historyStates),index=states.findIndex(s=>s.id===doc.activeHistoryState.id);
        if(index<1 || states[index-1].id!==request.restore_history)throw Error('Single undo checkpoint mismatch');
        doc.activeHistoryState=states[index-1];
        if(doc.activeHistoryState.id!==request.restore_history)throw Error('Single undo readback mismatch');
      }
      accept(run);return {verified:true,...await read(run)};
    },{commandName:'Menu isolated test '+step,timeOut:0});
  }
  return {read,guard,accept,execute};
}

module.exports={implicitShapeStroke,effectPayload,sameDescriptor,documentLayerCount,layerEffectQueries,checkedLayerEffects,readLayerEffects,createStabilityFixture};
