const {implicitShapeStroke,sameDescriptor,documentLayerCount,readLayerEffects}=require('./core.js');

function clipboardLayerWritable(layer,selected) {
  return !(layer.isBackgroundLayer || layer.allLocked || selected && (layer.locked || layer.pixelsLocked ||
    layer.positionLocked || layer.transparentPixelsLocked));
}

function createClipboardRoutes(ps,session,captureSelection,paintClipboard,caps,setLabel,hostVersion,textTools) {
  let textFormat=null;
  let lastPasteCommand='',clipboardChoice=null,clipboardSerial=0;
  function clipboardWritable(layer,firstParent) {
    for(let current=layer;current;current=current===layer && firstParent!==undefined?firstParent:current.parent){
      if(!clipboardLayerWritable(current,current===layer))return false;
    }
    return true;
  }
  function hasKnownStyleClipboard() {
    return lastPasteCommand==='pasteStyle' && caps.styleClipboard();
  }
  function clipboardParentID(parent,documentID) {
    if(!parent)return null;
    const id=parent.id;
    if(id===documentID)return null;
    if(!Number.isSafeInteger(id) || id<=0)throw Error('剪贴板源图层父组不可读取');
    return id;
  }
  function clipboardHistory(doc) {
    try {
      const id=doc.activeHistoryState?.id;
      if(Number.isSafeInteger(id) && id>=0)return id;
    }catch(_){}
    return null;
  }
  function supportsPaintClipboard(doc,layers,knownKind) {
    const k=ps.constants.LayerKind;
    return layers.length<=128 && doc.mode===ps.constants.DocumentMode.RGB &&
      [ps.constants.BitsPerChannelType.EIGHT,ps.constants.BitsPerChannelType.SIXTEEN].includes(doc.bitsPerChannel) &&
      layers.every(layer=>[k.SOLIDFILL,k.GRADIENTFILL,k.PATTERNFILL].includes(knownKind??layer.kind));
  }
  async function clipboardOptions(mode,keepSource=false,{preferKnownFill=false,directCopy=null}={}) {
    if(!['copy','paste'].includes(mode))throw Error('无效的剪贴板操作');
    const doc=ps.app.activeDocument,document_id=doc.id,layers=Array.from(doc.activeLayers);
    // A sole selected layer is also the active layer. Reuse the same fresh
    // DOM read for eligibility and binding, then revalidate after the reads.
    const single=layers.length===1, id=single?layers[0].id:null;
    const target=single?{session,document_id,active_layer_id:id,layer_ids:[id]}:await captureSelection();
    if(target.document_id!==document_id)throw Error('剪贴板目标已改变');
    const copying=mode==='copy';
    if(!layers.length || copying && layers.length!==1)return {target,commands:[]};
    const k=ps.constants.LayerKind;
    // D and D+C share the fill shortcut with text. C alone still copies
    // native effects, including when the destination will not be text.
    const textSource=copying&&(!directCopy||directCopy==='shape.copyFill'||directCopy==='shape.copyFillStyle')&&
      textTools&&k.TEXT!==undefined&&layers[0].kind===k.TEXT;
    if(textSource)return {target,commands:[directCopy||'copyStyle'],kind:k.TEXT,history:clipboardHistory(doc),textSource:true};
    if(!copying&&textFormat){
      const ids=layers.map(layer=>layer.id);
      if(ids.length!==target.layer_ids.length||target.layer_ids.some(id=>!ids.includes(id)))
        throw Error('粘贴文字样式前选区已改变');
      const allowed=layers.length<=64&&layers.every(layer=>layer.kind===k.TEXT&&clipboardWritable(layer));
      return {target,commands:allowed?['pasteStyle']:[]};
    }
    const fillKinds={solidColorLayer:k.SOLIDFILL,gradientLayer:k.GRADIENTFILL,patternLayer:k.PATTERNFILL};
    const saved=copying || lastPasteCommand==='pasteStyle'?null:paintClipboard.contents();
    const knownFill=preferKnownFill && single && lastPasteCommand==='shape.pasteFill' && saved?.part==='Fill';
    const kind=(keepSource || knownFill) && single?layers[0].kind:undefined;
    const shapeCandidates=(copying || lastPasteCommand!=='pasteStyle' && paintClipboard.available()) && supportsPaintClipboard(doc,layers,kind);
    const writable=(!copying || shapeCandidates) && layers.every(layer=>clipboardWritable(layer));
    const possibleShape=writable && shapeCandidates;
    const history=keepSource?clipboardHistory(doc):null;
    // A copy is single-layer. Ask for effects and vector-mask eligibility in
    // one host call, with a property read fallback on older descriptors.
    const effects=copying?(await readLayerEffects(ps,doc,target.layer_ids,possibleShape,false,keepSource && possibleShape))[0]:null;
    // A same-type fill is valid with or without a vector mask. Its modal
    // transaction still reads the mask and checks the actual layer before writing.
    const fillKind=knownFill?fillKinds[saved.fill?._obj]:undefined;
    const directFill=possibleShape && fillKind!==undefined && kind===fillKind;
    let shape=false,strokeColorTarget=true;
    if(possibleShape && typeof effects?.hasVectorMask==='boolean')shape=effects.hasVectorMask;
    else if(possibleShape && !directFill){
      shape=true;
      for(let start=0;start<target.layer_ids.length;start+=8){
        const ids=target.layer_ids.slice(start,start+8);
        const colorOnly=saved?.part==='StrokeColor';
        const results=colorOnly?await readLayerEffects(ps,doc,ids,true):await ps.action.batchPlay(ids.map(id=>({_obj:'get',_target:[{_ref:'property',_property:'hasVectorMask'},
          {_ref:'layer',_id:id},{_ref:'document',_id:doc.id}],_options:{dialogOptions:'dontDisplay'}})),{});
        if(colorOnly && !results.every(item=>item.AGMStrokeStyleInfo?.strokeStyleContent?._obj==='solidColorLayer'))strokeColorTarget=false;
        if(results.length!==ids.length || !results.every(item=>item?.hasVectorMask===true)){shape=false;break;}
      }
    }
    const style=copying?Object.keys(effects.layerEffects??{}).some(key=>!['_obj','scale'].includes(key)):
      writable && (caps.styleClipboard() || !shape);
    let parent;
    if(single){
      const current=ps.app.activeDocument,selected=current.activeLayers;
      if(current.id!==document_id || selected.length!==1 || selected[0].id!==id ||
         ps.app.activeDocument.id!==document_id)throw Error('剪贴板目标已改变');
      if(keepSource && possibleShape && history!==null && effects.parentLayerID===undefined)
        parent=clipboardParentID(selected[0].parent,document_id);
      if(keepSource && clipboardHistory(current)!==history)throw Error('剪贴板历史已改变');
    } else {
      const latest=await captureSelection();
      if(latest.document_id!==document_id || latest.active_layer_id!==target.active_layer_id ||
         latest.layer_ids.join(',')!==target.layer_ids.join(','))throw Error('剪贴板目标已改变');
    }
    const commands=[];
    if(copying){
      if(possibleShape)commands.push('shape.copyFill');
      if(style)commands.push('copyStyle');
      if(possibleShape && style)commands.push('shape.copyFillStyle');
      if(shape){
        commands.push('shape.copyPaint');
        if(effects.AGMStrokeStyleInfo){
          commands.push('shape.copyStroke');
          if(effects.AGMStrokeStyleInfo.strokeStyleContent?._obj==='solidColorLayer' &&
             effects.AGMStrokeStyleInfo.strokeStyleContent.color)commands.push('shape.copyStrokeColor');
        }
      }
    }else{
      if(saved && lastPasteCommand==='shape.paste'+saved.part && possibleShape && strokeColorTarget){
        const fillOnly=saved.part==='Fill' || saved.part==='FillStyle';
        if(directFill || shape || fillOnly && layers.every(layer=>layer.kind===fillKinds[saved.fill._obj]))
          commands.push('shape.paste'+saved.part);
      }
      if(style && (!lastPasteCommand || lastPasteCommand==='pasteStyle'))commands.push('pasteStyle');
    }
    return keepSource?{target,commands,history,row:effects,kind,parent}:{target,commands,...(directFill?{route:'known-shape-fill'}:{})};
  }
  function rememberClipboardCopy(command,result) {
    if(result.verified && !result.cancelled && result.count>0){
      textFormat=null;
      const part=paintClipboardPart(command);
      if(part)caps.clearStyle?.();
      lastPasteCommand=part?'shape.paste'+part:'pasteStyle';
    }
  }
  async function clipboardSmartCopy(payload,request) {
    const checkExpiry=()=>{
      if(!Number.isFinite(request?.expires_at_ms) || Date.now()>request.expires_at_ms)throw Error('复制请求已过期');
    };
    checkExpiry();
    if(!payload || typeof payload!=='object' || Array.isArray(payload))throw Error('无效剪贴板请求');
    const keys=Object.keys(payload).sort().join(',');
    if(keys==='command,target'){
      const {command,target}=payload;
      if(!/^shape\.copy(Fill|Paint|Stroke|StrokeColor)$/.test(command) || target?.session!==session)
        throw Error('无效的固定目标复制请求');
      const result=await setLabel({...request,target,command});
      return {target,executed:true,command,...result};
    }
    let source,command,optionsMs=0;
    if(keys==='direct'){
      clipboardChoice=null;
      const wanted=payload.direct;
      if(!/^(copyStyle|shape\.copy(?:Fill|FillStyle))$/.test(wanted))throw Error('无效的直出复制请求');
      const started=Date.now();
      source=await clipboardOptions('copy',true,{directCopy:wanted});checkExpiry();
      optionsMs=Date.now()-started;
      if(!source.commands.includes(wanted))return {target:source.target,commands:[],last_paste_command:lastPasteCommand};
      command=wanted;
    }else if(keys){
      if(keys!=='cache_token,command,target' || typeof payload.cache_token!=='string' ||
          payload.cache_token!==clipboardChoice?.token)throw Error('剪贴板选项已过期');
      source=clipboardChoice;clipboardChoice=null;
      command=payload.command;
      if(Date.now()>source.until || !source.commands.includes(command) || !sameDescriptor(source.target,payload.target))
        throw Error('剪贴板选项或目标已改变');
    }else{
      clipboardChoice=null;
      const started=Date.now();
      source=await clipboardOptions('copy',true);checkExpiry();
      optionsMs=Date.now()-started;
      const {target,commands}=source;
      if(commands.length===0)return {target,commands};
      if(commands.length>1){
        source.token=session+':clipboard:'+String(++clipboardSerial);
        source.until=Date.now()+10000;
        clipboardChoice=source;
        return {target,commands,cache_token:source.token};
      }
      command=commands[0];
    }
    const {target,history,row,kind,parent}=source,part=source.textSource?null:paintClipboardPart(command);
    const clock=keys && part?(typeof performance!=='undefined' && typeof performance.now==='function'?()=>performance.now():Date.now):null;
    const started=clock?.();
    const paint=part && history!==null?paintClipboard.prepareCopy(row,target,parent):null;
    let guardCount=0,guardMs=0;
    function checkLease(){
      checkExpiry();
      if(source.until!==undefined && Date.now()>source.until)throw Error('剪贴板选项已过期');
    }
    function checkSource(){
      const before=clock?.();
      try {
        checkLease();
        const doc=ps.app.activeDocument,selected=doc.activeLayers,layer=selected[0];
        if(target.session!==session || doc.id!==target.document_id || selected.length!==1 || layer?.id!==target.active_layer_id ||
           (source.textSource && layer.kind!==kind))
          throw Error('剪贴板目标或历史已改变');
        if(part){
          const liveKind=layer.kind,liveParent=layer.parent??null;
          if(liveKind!==kind || !supportsPaintClipboard(doc,[layer],liveKind) || !clipboardWritable(layer,liveParent))
            throw Error('形状或祖先已锁定或类型已改变');
          const expectedParent=paint?paint.parent:parent;
          if(expectedParent!==undefined && clipboardParentID(liveParent,doc.id)!==expectedParent)
            throw Error('剪贴板源图层父组已改变');
        }
        if(clipboardHistory(doc)!==history || ps.app.activeDocument.id!==target.document_id)
          throw Error('剪贴板目标或历史已改变');
      }finally{
        if(clock){guardCount++;guardMs+=clock()-before;}
      }
    }
    const fixed={...request,target,command};
    // Reuse the one-shot chooser guard when the next key was already
    // pressed during this direct copy. Store identity only for text.
    function pairToken(){
      if(keys!=='direct' || history===null || command==='shape.copyFillStyle' ||
          !textTools || ps.constants.LayerKind.TEXT===undefined || kind!==ps.constants.LayerKind.TEXT)return {};
      const token=session+':clipboard:'+String(++clipboardSerial);
      clipboardChoice={token,target,history,kind,textSource:true,commands:['shape.copyFillStyle'],until:Date.now()+6000};
      return {pair_token:token};
    }
    let result;
    if(source.textSource){
      if(source.token)checkSource();
      const format=await textTools.copyFormat(fixed,checkSource);
      checkSource();
      if(!format && source.token)throw Error('文字图层没有可合并的图层效果');
      if(!format)return {target,commands:[],last_paste_command:lastPasteCommand};
      caps.clearStyle?.();
      textFormat=format;
      lastPasteCommand='text.format';
      return {target,executed:true,command,verified:true,count:1,text_format:true,
        ...(format.effects?{text_effects:true}:{}),...pairToken(),last_paste_command:lastPasteCommand};
    }
    if(paint)result=await paintClipboard.copyPrepared(fixed,paint,checkSource);
    else if(command==='copyStyle' && history!==null){
      checkLease();
      result=await caps.execute(fixed,{effects:row.layerEffects,check:checkSource,cachedSelection:true,optionsMs});
    }else{
      // Missing history or paint data still uses the validated fixed-target path.
      checkSource();
      result=!part && history!==null?await caps.execute(fixed,{effects:row.layerEffects,check:checkSource}):await setLabel(fixed);
    }
    rememberClipboardCopy(command,result);
    const timing=clock?{copy_timing:{route:paint?'cached':'fixed-read',checks:guardCount,
      guard_ms:Math.max(0,Math.round(guardMs)),total_ms:Math.max(0,Math.round(clock()-started))}}:{};
    return {target,executed:true,command,last_paste_command:lastPasteCommand,...result,...timing,
      ...(result.verified && !result.cancelled?pairToken():{})};
  }
  function clearChoice() { clipboardChoice=null; }
  function pasteTextFormat(request) {
    return textFormat?textTools.pasteFormat(request,textFormat):null;
  }
  return {clipboardOptions,clipboardSmartCopy,hasKnownStyleClipboard,clearChoice,rememberClipboardCopy,pasteTextFormat};
}

function paintClipboardPart(command) {
  return /^shape\.(?:copy|paste)(Paint|Fill|Stroke|StrokeColor|FillStyle)$/.exec(command)?.[1];
}

function createPaintClipboard(ps,session,capture,selectionContext,readTree,shapePaint,captureSingleFill=null) {
  let clipboard=null;
  const clone=v=>JSON.parse(JSON.stringify(v));
  const same=sameDescriptor;
  const invariantKeys=['layerKind','hasVectorMask','hasUserMask','userMaskFeather','userMaskDensity','vectorMaskFeather','vectorMaskDensity',
    'layerEffects','fillOpacity','opacity','mode','group','visible','name','layerLocking'];
  const target=(id,doc)=>[{_ref:'layer',_id:id},{_ref:'document',_id:doc}];
  const memberFields=['layerID','parentLayerID','layerSection','itemIndex','adjustment','AGMStrokeStyleInfo','background',...invariantKeys];
  const describe=(id,doc)=>({_obj:'multiGet',_target:{_ref:target(id,doc)},extendedReference:[memberFields],
    options:{failOnMissingProperty:false,failOnMissingElement:false},_options:{dialogOptions:'dontDisplay'}});
  const vectorPath=(id,doc)=>({_obj:'get',_target:[{_ref:'property',_property:'pathContents'},
    {_ref:'path',_enum:'path',_value:'vectorMask'},...target(id,doc)],_options:{dialogOptions:'dontDisplay'}});
  async function batch(commands) {
    const values=await ps.action.batchPlay(commands,{});
    if(values.length!==commands.length || values.some(v=>!v || v._obj==='error'))throw Error(values.find(v=>v?._obj==='error')?.message || '形状外观读写失败');
    return values;
  }
  function guard(context,request,accepted=false){if(context.isCancelled || !accepted && Date.now()>request.expires_at_ms)throw Error('Cancelled or expired');}
  async function identity(expected,readTarget=capture){const now=await readTarget();if(!same(now,expected))throw Error('形状外观目标已改变');return now;}
  function checkLock(row,id,group) {
    const locks=row.layerLocking;
    if(!locks || row.layerID!==id || locks.protectAll || !group && (row.background || locks.protectComposite || locks.protectPosition || locks.protectTransparency))
      throw Error('形状或祖先已锁定');
  }
  async function ancestry(layer,doc,check,count=null) {
    const seen=new Set(),positions=[];
    let row=layer,id=layer.layerID;
    while(!seen.has(id) && seen.size<64){
      const group=id!==layer.layerID;
      if(group && row.layerSection?._value!=='layerSectionStart')return null;
      checkLock(row,id,group);
      if(count!==null){
        if(!Number.isInteger(row.itemIndex) || row.itemIndex<1 || row.itemIndex>count+1)return null;
        positions.push([id,row.parentLayerID,row.itemIndex]);
      }
      if(row.parentLayerID===-1 || row.parentLayerID===0)return positions;
      if(!Number.isInteger(row.parentLayerID) || row.parentLayerID<=0)return null;
      seen.add(id);id=row.parentLayerID;check();
      [row]=await batch([{_obj:'get',_target:target(id,doc),_options:{dialogOptions:'dontDisplay'}}]);
    }
    return null;
  }
  async function snapshot(expected,context,request,accepted=false,scope=null,readTarget=capture) {
    guard(context,request,accepted);await identity(expected,readTarget);
    const doc=ps.app.activeDocument;
    const gradient=request.command==='gradient.pasteLayers'?request.gradient:null;
    if(gradient){
      if(!same(shapePaint.documentColor(doc),gradient.color))throw Error('粘贴渐变需要相同的颜色模式、位深和配置文件');
    }else if(doc.mode!==ps.constants.DocumentMode.RGB || ![ps.constants.BitsPerChannelType.EIGHT,ps.constants.BitsPerChannelType.SIXTEEN].includes(doc.bitsPerChannel))
      throw Error('形状外观仅支持RGB8／16位文档');
    const part=paintClipboardPart(request.command);
    const fillOnly=part==='Fill' || part==='FillStyle';
    const ids=expected.layer_ids,copying=request.command.startsWith('shape.copy');
    if(copying && ids.length!==1)throw Error('复制形状外观需要单选');
    if(!ids.length || ids.length>128)throw Error('请选择1至128个未锁定形状图层');
    const rows=[],paths=[];
    const tryTargeted=scope!=='tree' && part && !copying && ids.length===1;
    let total=null;
    if(tryTargeted){
      try {
        const [row,count,path]=await batch([describe(ids[0],doc.id),documentLayerCount(doc.id),
          ...(!fillOnly?[vectorPath(ids[0],doc.id)]:[])]);
        rows.push(row);if(path)paths.push(path);
        if(Number.isInteger(count.numberOfLayers) && count.numberOfLayers>=1)total=count.numberOfLayers;
      }catch(error){if(scope==='targeted')throw error;}
    }
    if(!rows.length && part && !copying && !fillOnly && ids.length===1){
      // Shape paste requires a vector mask. Both reads use the same fixed ID
      // and can be obtained together without changing selection or history.
      guard(context,request,accepted);
      const [row,path]=await batch([describe(ids[0],doc.id),vectorPath(ids[0],doc.id)]);
      rows.push(row);paths.push(path);
    }else if(!rows.length){
      for(let start=0;start<ids.length;start+=8){guard(context,request,accepted);
        rows.push(...await batch(ids.slice(start,start+8).map(id=>describe(id,doc.id))));}
    }
    if(rows.some((v,i)=>v.layerID!==ids[i] || (v.hasVectorMask?
        !['solidColorLayer','gradientLayer','patternLayer'].includes(v.adjustment?.[0]?._obj):
        fillOnly?!['solidColorLayer','gradientLayer','patternLayer'].includes(v.adjustment?.[0]?._obj):
        gradient?.channel!=='fill' || v.adjustment?.[0]?._obj!=='gradientLayer')))
      throw Error(gradient?'所选图层须全部支持该渐变通道；未修改':'整批仅支持带矢量蒙版的形状填充图层；未修改');
    const check=()=>guard(context,request,accepted);
    if(copying){
      // A copy needs the fresh source and its actual ancestor locks. The
      // rest of the document is only needed for paste's order/undo checks.
      const layer=rows[0];
      if(await ancestry(layer,doc.id,check)){
        await identity(expected);check();
        return {members:[{fill:layer.adjustment[0],stroke:layer.AGMStrokeStyleInfo??null,effects:layer.layerEffects??null}]};
      }
      // Older descriptors can omit ancestry. Use the existing validated tree.
    }
    const member=(v,order,path)=>{
      if(v.hasVectorMask && !path)throw Error('形状路径读取不完整');
      return {id:v.layerID,order,path:path??null,invariants:Object.fromEntries(invariantKeys.map(k=>[k,v[k]??null])),
        fill:v.adjustment[0],stroke:v.AGMStrokeStyleInfo??null};
    };
    async function finish(scope,members){
      await identity(expected,readTarget);check();
      const result={scope,identity:expected,members};
      if(JSON.stringify(result).length>4000000)throw Error('形状外观过于复杂，请减少批量图层');
      return result;
    }
    if(tryTargeted && total!==null){
      const row=rows[0],positions=await ancestry(row,doc.id,check,total);
      if(positions){
        // Preserve the exact vector path, including control points that have
        // the same mask bounds, while avoiding unrelated tree descriptors.
        if(row.hasVectorMask && !paths.length){check();paths.push(...await batch([vectorPath(row.layerID,doc.id)]));}
        return finish('targeted',[member(row,[total,positions],paths[0]?.pathContents)]);
      }
    }
    if(scope==='targeted')throw Error('形状位置或父组读回不可用');
    const tree=await readTree(doc),parents=new Map(tree.rows.map(v=>[v.layerID,v.parentLayerID>0?v.parentLayerID:null])),descriptors=new Map(rows.map(v=>[v.layerID,v])),checked=new Set();
    async function checkMember(id){if(checked.has(id))return;let row=descriptors.get(id);if(!row){[row]=await batch([{_obj:'get',_target:target(id,doc.id),_options:{dialogOptions:'dontDisplay'}}]);descriptors.set(id,row);}
      checkLock(row,id,tree.groups.get(id));
      if(!parents.has(id))throw Error('形状成员已改变');checked.add(id);const parent=parents.get(id);if(parent!==null)await checkMember(parent);}
    for(const id of ids)await checkMember(id);
    if(copying){
      await identity(expected);guard(context,request);
      const layer=rows[0];
      return {members:[{fill:layer.adjustment[0],stroke:layer.AGMStrokeStyleInfo??null,effects:layer.layerEffects??null}]};
    }
    const vectorIDs=rows.filter(row=>row.hasVectorMask).map(row=>row.layerID);
    if(!paths.length)for(let start=0;start<vectorIDs.length;start+=8){guard(context,request,accepted);
      paths.push(...await batch(vectorIDs.slice(start,start+8).map(id=>vectorPath(id,doc.id))));}
    const pathByID=new Map(vectorIDs.map((id,i)=>[id,paths[i]?.pathContents]));
    const orders=new Map();
    for(const row of tree.rows){const parent=parents.get(row.layerID);if(!orders.has(parent))orders.set(parent,[]);orders.get(parent).push(row.layerID);}
    return finish('tree',rows.map(v=>{
      const parent=parents.get(v.layerID);
      return member(v,[parent,orders.get(parent)],pathByID.get(v.layerID));
    }));
  }
  async function choose(ids,active,doc) {
    const ordered=ids.filter(id=>id!==active).concat(active);
    await batch(ordered.map((id,i)=>({_obj:'select',_target:target(id,doc),makeVisible:false,
      ...(i?{selectionModifier:{_enum:'selectionModifierType',_value:'addToSelection'}}:{}),_options:{dialogOptions:'dontDisplay'}})));
  }
  function prepareCopy(row,expected,parentFallback) {
    if(!row?.layerLocking || row.parentLayerID!==undefined && !Number.isInteger(row.parentLayerID) ||
        row.parentLayerID===undefined && parentFallback===undefined ||
        !['solidColorLayer','gradientLayer','patternLayer'].includes(row.adjustment?.[0]?._obj))return null;
    checkLock(row,expected.active_layer_id,false);
    const parent=row.parentLayerID===undefined?parentFallback:row.parentLayerID>0?row.parentLayerID:null;
    return {fill:row.adjustment[0],stroke:row.AGMStrokeStyleInfo??null,effects:row.layerEffects??null,parent};
  }
  function copiedValue(part,{fill,stroke,effects}) {
    // Missing native stroke is the standard disabled stroke. A concrete
    // descriptor is needed when replacing a target's existing stroke.
    const defaultStroke={_obj:'strokeStyle',strokeStyleVersion:2,strokeEnabled:false,fillEnabled:true,
      strokeStyleLineWidth:{_unit:'pixelsUnit',_value:1},strokeStyleContent:{_obj:'solidColorLayer',color:{_obj:'RGBColor',red:0,grain:0,blue:0}}};
    if(part==='Stroke' && !stroke || part==='StrokeColor' &&
       (stroke?.strokeStyleContent?._obj!=='solidColorLayer' || !stroke.strokeStyleContent.color))
      throw Error('当前形状没有可复制的描边或描边颜色');
    if(part==='FillStyle' && !Object.keys(effects??{}).some(key=>!['_obj','scale'].includes(key)))
      throw Error('当前图层没有可复制的样式');
    const next=clone({part,...(['Fill','FillStyle','Paint'].includes(part)?{fill}:{}),
      ...(part==='Paint' || part==='Stroke'?{stroke:stroke??defaultStroke,implicitStroke:stroke===null}:{}),
      ...(part==='StrokeColor'?{color:stroke.strokeStyleContent.color}:{}),
      ...(part==='FillStyle'?{effects}:{})});
    if(JSON.stringify(next).length>524288)throw Error('形状外观过于复杂');
    return next;
  }
  function storeCopy(next,feedback=null) {
    clipboard=next;
    return {verified:true,count:1,shape_clipboard_available:true,selection_context:feedback};
  }
  async function copyPrepared(request,source,checkSource) {
    const part=paintClipboardPart(request.command),next=copiedValue(part,source);
    checkSource();
    if(part==='FillStyle')return ps.core.executeAsModal(async context=>{
      guard(context,request);checkSource();
      await batch([{_obj:'copyEffects',_options:{dialogOptions:'dontDisplay'}}]);
      checkSource();return storeCopy(next);
    },{commandName:'复制填充和图层样式',timeOut:0});
    return storeCopy(next);
  }
  async function execute(request,deferFillFeedback=false) {
    const part=paintClipboardPart(request.command),copying=!!part && request.command.startsWith('shape.copy');
    const gradient=request.command==='gradient.pasteLayers';
    const gradientClipboard=gradient?request.gradient:null;
    if(!gradient && !part)throw Error('Unknown paint clipboard command');
    if(gradient && (!gradientClipboard || !['fill','stroke'].includes(gradientClipboard.channel) ||
        !gradientClipboard.color || gradientClipboard.paint?.kind!=='gradient'))throw Error('请先复制渐变');
    if(copying && part!=='FillStyle'){
      const expected=request.target,context={isCancelled:false};
      if(expected?.session!==session)throw Error('形状剪贴板会话已改变');
      const {members}=await snapshot(expected,context,request);
      return storeCopy(copiedValue(part,members[0]),selectionContext());
    }
    const knownSingleFill=deferFillFeedback===true && request.command==='shape.pasteFill' && request.target?.layer_ids?.length===1;
    const timings=knownSingleFill?{}:null;
    // The known route has a frozen single-layer target. Keep each fresh
    // capture check and skip only the generic selection-size dispatch read.
    const readTarget=knownSingleFill && captureSingleFill?captureSingleFill:capture;
    let stageStarted=timings?Date.now():0;
    function recordStage(name) {
      if(!timings)return;
      const now=Date.now();
      timings[name]=now-stageStarted;
      stageStarted=now;
    }
    let uncertain=false;
    try{return await ps.core.executeAsModal(async context=>{
      recordStage('modal_wait_ms');
      guard(context,request);const expected=request.target;
      if(expected?.session!==session)throw Error('形状剪贴板会话已改变');
      if(!copying && !gradient && clipboard?.part!==part)throw Error('请先复制形状填充与描边；重启PS后需要重新复制');
      const before=await snapshot(expected,context,request,false,null,readTarget),doc=expected.document_id;
      recordStage('before_snapshot_ms');
      if(copying){
        const next=copiedValue(part,before.members[0]);
        // Photoshop's effects clipboard preserves custom contours and presets.
        await identity(expected);guard(context,request);
        await batch([{_obj:'copyEffects',_options:{dialogOptions:'dontDisplay'}}]);
        await identity(expected);
        return storeCopy(next,selectionContext());
      }
      const wanted=clone(gradient?gradientClipboard:clipboard);
      const commands=before.members.map(member=>{
        if(gradient)return shapePaint.gradientPaste(member,wanted);
        if(!member.path){
          if(member.fill._obj!==wanted.fill?._obj)throw Error('普通填充图层需要相同的填充类型');
          return wanted.fill;
        }
        if(part==='StrokeColor'){
          if(!member.stroke || member.stroke.strokeStyleContent?._obj!=='solidColorLayer')
            throw Error('粘贴描边颜色需要已有纯色描边');
          return {_obj:'shapeStyle',strokeStyle:{...member.stroke,
            strokeStyleContent:{...member.stroke.strokeStyleContent,color:wanted.color}}};
        }
        const stroke=part==='Stroke'?{...wanted.stroke,fillEnabled:member.stroke?.fillEnabled??true}:wanted.stroke;
        return {_obj:'shapeStyle',...(wanted.fill?{fillContents:wanted.fill}:{}),...(stroke?{strokeStyle:stroke}:{})};
      });
      let open=false,history;
      try {
        guard(context,request);await identity(expected,readTarget);
        const title={Fill:'粘贴填充',Stroke:'粘贴描边',StrokeColor:'粘贴描边颜色',FillStyle:'粘贴填充和图层样式',Paint:'粘贴形状填充与描边'};
        recordStage('prepare_write_ms');
        history=await context.hostControl.suspendHistory({documentID:doc,name:gradient?'粘贴渐变':title[part]});open=true;
        recordStage('history_open_ms');
        const singlePaste=!gradient && before.members.length===1;
        let accepted=false;
        for(const [index,member] of before.members.entries()){
          guard(context,request,accepted);
          if(!singlePaste)await batch([{_obj:'select',_target:target(member.id,doc),makeVisible:false,_options:{dialogOptions:'dontDisplay'}}]);
          const current=await readTarget();
          if(current.session!==session || current.document_id!==doc || current.active_layer_id!==member.id || current.layer_ids.join(',')!==String(member.id))throw Error('形状粘贴目标已改变');
          guard(context,request,accepted);accepted=true;
          await batch([{_obj:'set',_target:[{_ref:'contentLayer',_enum:'ordinal',_value:'targetEnum'}],
            to:commands[index],_options:{dialogOptions:'dontDisplay'}},
            ...(part==='FillStyle'?[{_obj:'pasteEffects',_options:{dialogOptions:'dontDisplay'}}]:[])]);
        }
        // A single target stays selected. The post-write snapshot verifies
        // this and rolls back if Photoshop returned a different selection.
        if(!singlePaste)await choose(expected.layer_ids,expected.active_layer_id,doc);
        recordStage('write_ms');
        const after=await snapshot(expected,context,request,true,before.scope,readTarget);
        for(let i=0;i<before.members.length;i++){
          const {fill:a,stroke:b,...rest}=after.members[i],{fill,stroke,...original}=before.members[i];
          const matches=gradient?shapePaint.gradientPasted({fill,stroke},{fill:a,stroke:b},wanted):
            same(a,wanted.fill??fill) && (same(b,commands[i].strokeStyle??stroke) ||
              (wanted.implicitStroke || !stroke && !commands[i].strokeStyle) && implicitShapeStroke(b));
          if(part==='FillStyle')original.invariants={...original.invariants,layerEffects:wanted.effects};
          if(!same(rest,original) || !matches){
            if(gradient)throw Error(!same(rest,original)?'渐变粘贴后图层路径、蒙版或顺序读回不符':'粘贴渐变或未编辑通道读回不符');
            throw Error('形状外观／路径／蒙版／顺序读回不符');
          }
        }
        recordStage('after_snapshot_ms');
        guard(context,request,true);open=false;uncertain=true;await context.hostControl.resumeHistory(history,true);uncertain=false;
        recordStage('history_commit_ms');
        const result={verified:true,count:before.members.length,placement_moves:0,shape_clipboard_available:clipboard!==null};
        // The smart single-fill receipt can release Python now. The mailbox
        // worker will refresh the current menu context after both result files.
        if(timings)return {...result,paint_paste_timing:{...timings,feedback_prepare_ms:0}};
        return {...result,selection_context:selectionContext()};
      } catch(error){
        if(open)try {
          open=false;await context.hostControl.resumeHistory(history,false);
          await choose(expected.layer_ids,expected.active_layer_id,doc);
          // Cancellation/expiry stops writes, but never suppresses rollback
          // verification. Only the original owned transaction is inspected.
          const restored=await snapshot(expected,{isCancelled:false},{...request,expires_at_ms:Date.now()+30000},false,before.scope);
          if(!same(restored,before))uncertain=true;
        }catch(_){uncertain=true;}
        throw error;
      }
    },{commandName:copying?'复制形状填充与描边':gradient?'粘贴渐变':'粘贴形状填充与描边',timeOut:0});
    }catch(error){
      if(!uncertain)throw error;
      const wrapped=Error(String(error));wrapped.resultUnknown=true;throw wrapped;
    }
  }
  return {execute,prepareCopy,copyPrepared,available:()=>clipboard!==null,contents:()=>clipboard};
}

module.exports={createClipboardRoutes,createPaintClipboard,paintClipboardPart,clipboardLayerWritable};
