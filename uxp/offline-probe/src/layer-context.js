function extendedLabelColors(ps) {
  // Accepted values are verified against every selected layer in the modal.
  return typeof ps.action?.batchPlay==='function' && typeof ps.core?.executeAsModal==='function';
}
function selectionKind(k,kind,background) {
  if(background)return 'background';
  for(const [key,name] of [['NORMAL','pixel'],['GROUP','group'],['TEXT','text'],['SMARTOBJECT','smart'],
      ['SOLIDFILL','shape-fill'],['GRADIENTFILL','shape-fill'],['PATTERNFILL','shape-fill']])
    if(k[key]!==undefined && kind===k[key])return name;
  const adjustment=['BLACKANDWHITE','BRIGHTNESSCONTRAST','CHANNELMIXER','COLORBALANCE','COLORLOOKUP',
    'CURVES','EXPOSURE','GRADIENTMAP','HUESATURATION','INVERSION','LEVELS','PHOTOFILTER',
    'POSTERIZE','SELECTIVECOLOR','THRESHOLD','VIBRANCE','GRAIN','CLARITY'];
  if(adjustment.some(key=>k[key]!==undefined && kind===k[key]))return 'adjustment';
  return Object.values(k).includes(kind)?'other':'unknown';
}
function selectionQuickMask(constants,mode,depth,ids,kinds,background,locked,parentLocked,sameParent) {
  const modes=constants.DocumentMode || {},depths=constants.BitsPerChannelType || {};
  const layered=['RGB','CMYK','LAB','GRAYSCALE'].some(key=>modes[key]!==undefined && mode===modes[key]);
  // With no selection, create at the root. Grouping needs existing layers.
  let mask=layered && !parentLocked && !kinds.includes('unknown')?3:0;
  if(mask && ids.length && !background && !locked && sameParent)mask|=4;
  if(mask && [depths.EIGHT,depths.SIXTEEN].some(v=>v!==undefined && depth===v)) {
    mask|=8;if(mode===modes.RGB)mask|=112;
  }
  return mask;
}
function nativeKinds(constants) {
  const k=constants.LayerKind;
  return {1:k.NORMAL,2:k.CURVES,3:k.TEXT,4:k.SOLIDFILL,5:k.SMARTOBJECT,6:k.VIDEO,8:k.LAYER3D,9:k.GRADIENTFILL,10:k.PATTERNFILL,11:k.SOLIDFILL};
}
function nativeModeDepth(constants,before) {
  const m=constants.DocumentMode,b=constants.BitsPerChannelType;
  const modes={RGBColor:m.RGB,CMYKColor:m.CMYK,labColor:m.LAB,grayscale:m.GRAYSCALE,
    bitmap:m.BITMAP,indexedColor:m.INDEXEDCOLOR,multichannel:m.MULTICHANNEL,duotone:m.DUOTONE};
  const mode=modes[before[4].mode?._value],depth=({8:b.EIGHT,16:b.SIXTEEN,32:b.THIRTYTWO})[before[5].depth];
  if(mode===undefined||depth===undefined)throw Error('Unsupported native document mode or depth');
  return {mode,depth};
}
// Photoshop 24.2 Windows has severe per-getter DOM overhead outside modal work.
// No host DOM objects or cross-request capability cache enter this read path.
async function nativeDocumentCount(ps,checkpoint=null) {
  if(checkpoint)await checkpoint();
  const rows=await ps.action.batchPlay([{_obj:'get',_target:[{_ref:'property',_property:'numberOfDocuments'},
    {_ref:'application',_enum:'ordinal',_value:'targetEnum'}],_options:{dialogOptions:'silent'}}],{});
  if(checkpoint)await checkpoint();
  const count=rows?.[0]?.numberOfDocuments;
  if(!Number.isInteger(count)||count<0)throw Error('Native document state unavailable');
  return count;
}
function nativeLayerScalar(target){
  return {_obj:'multiGet',_target:{_ref:target},
    extendedReference:[['layerID','parentLayerID','itemIndex','layerSection','layerKind','background','layerLocking']],
    options:{failOnMissingProperty:false,failOnMissingElement:false},_options:{dialogOptions:'silent'}};
}
// A warm single selection between two ordinary siblings needs no Layers
// collection. Read both neighbours, all ancestors and their locks afresh.
// Any ambiguous structure returns to the normal DOM reader. No tree scan.
async function idleMiddleSelection(ps,session,previous,checkpoint,activity){
  const docId=previous.document_id,id=previous.layer_ids[0];
  const scalar=ref=>nativeLayerScalar([ref,{_ref:'document',_id:docId}]);
  const byId=_id=>scalar({_ref:'layer',_id});
  const headers=['documentID','targetLayersIDs','numberOfLayers','hasBackgroundLayer','mode','depth']
    .map(name=>nativeSelectionProperty(name));
  async function read(commands){
    if(checkpoint)await checkpoint();
    const rows=await ps.action.batchPlay(commands,{});
    if(checkpoint)await checkpoint();
    if(!Array.isArray(rows)||rows.length!==commands.length||rows.some(v=>!v||v._obj==='error'))throw Error('Incomplete idle selection');
    activity.idle_descriptors+=rows.length;
    return rows;
  }
  const first=await read([...headers,byId(id)]),refs=first[1].targetLayersIDs,row=first[6];
  const bg=first[3].hasBackgroundLayer,count=first[2].numberOfLayers,index=row.itemIndex;
  if(first[0].documentID!==docId || !Array.isArray(refs) || refs.length!==1 || refs[0]._ref!=='layer' || refs[0]._id!==id ||
     typeof bg!=='boolean' || !Number.isInteger(count) || !Number.isInteger(index) || index<=(bg?2:1) || index>=count+Number(bg) ||
     row.layerID!==id || row.layerSection?._value!=='layerSectionContent' || row.background!==false ||
     !Number.isInteger(row.parentLayerID) || ![1,3,4,5,9,10,11].includes(row.layerKind))return null;
  const {mode,depth}=nativeModeDepth(ps.constants,first);
  const kind=selectionKind(ps.constants.LayerKind,nativeKinds(ps.constants)[row.layerKind],false);
  if(kind==='unknown' || kind==='other')return null;
  const commands=[byId(id)],data=[row],seen=new Set([id]);
  let locked=false,parentLocked=false;
  function checkLocks(layer){
    const locks=layer.layerLocking;
    if(typeof locks?.protectAll!=='boolean'||typeof locks.protectPosition!=='boolean')return false;
    if(locks.protectAll || locks.protectPosition)locked=true;
    if(layer!==row && locks.protectAll)parentLocked=true;
    return true;
  }
  if(!checkLocks(row))return null;
  const neighbours=[index+1,index-1].map(position=>scalar({_ref:'layer',_index:position-Number(bg)}));
  let parent=row.parentLayerID,position=index;
  if(parent>0)neighbours.push(byId(parent));
  const adjacent=await read(neighbours);
  for(let i=0;i<2;i++){
    const n=adjacent[i];
    if(n.itemIndex!==index+(i?-1:1) || n.layerSection?._value!=='layerSectionContent' || n.parentLayerID!==row.parentLayerID ||
       n.background!==false || !Number.isInteger(n.layerID) || n.layerID<=0 || seen.has(n.layerID))return null;
    seen.add(n.layerID);
  }
  commands.push(...neighbours);data.push(...adjacent);
  for(let level=0;parent>0;level++){
    if(level>=4 || seen.has(parent))return null;
    seen.add(parent);
    if(level){commands.push(byId(parent));data.push(...await read([commands[commands.length-1]]));}
    const group=data[data.length-1];
    if(group.layerID!==parent || group.layerSection?._value!=='layerSectionStart' ||
       !Number.isInteger(group.itemIndex) || group.itemIndex<=position || group.itemIndex>count+Number(bg) ||
       !Number.isInteger(group.parentLayerID) || !checkLocks(group))return null;
    parent=group.parentLayerID;position=group.itemIndex;
  }
  const close=[...headers.slice(2),...headers.slice(0,2)];
  const last=await read([...commands,...close]);
  if(JSON.stringify(last)!==JSON.stringify([...data,...first.slice(2,6),...first.slice(0,2)]))return null;
  const ids=[id];
  return {session,document_id:docId,layer_ids:ids,selection_count:1,kind,types:[kind],background:false,
    locked,same_parent:true,mask:locked?3:15,quick_mask:selectionQuickMask(ps.constants,mode,depth,ids,[kind],false,locked,parentLocked,true),
    ...(row.parentLayerID>0?{collapse_group_ids:[row.parentLayerID]}:{})};
}
async function nativeSelectionContext(ps,session,reader,checkpoint=null,targeted=true,plan={total:null,single:true}) {
  if(await nativeDocumentCount(ps,checkpoint)===0)return {session,document_id:null,layer_ids:[],kind:'none',mask:0};
  const tick=async()=>{if(checkpoint)await checkpoint();};
  const ref=[{_ref:'document',_enum:'ordinal',_value:'targetEnum'}];
  const property=name=>({_obj:'get',_target:[{_ref:'property',_property:name},...ref],_options:{dialogOptions:'silent'}});
  async function batch(commands,required=commands.length){await tick();const result=await ps.action.batchPlay(commands,{});await tick();
    if(!Array.isArray(result)||result.length!==commands.length||result.slice(0,required).some(v=>!v||v._obj==='error'))throw Error('Native selection unavailable');return result;}
  function identity(rows){
    const id=rows[0].documentID,refs=rows[1].targetLayersIDs;
    if(!Number.isInteger(id)||id<=0||!Array.isArray(refs)||refs.some(x=>x?._ref!=='layer'||!Number.isInteger(x._id)||x._id<=0))throw Error('Invalid native selection identity');
    const ids=refs.map(x=>x._id).sort((a,b)=>a-b);if(new Set(ids).size!==ids.length)throw Error('Duplicate native selection');return {id,ids};
  }
  const scalar=nativeLayerScalar;
  const headers=()=>['documentID','targetLayersIDs','numberOfLayers','hasBackgroundLayer','mode','depth'].map(property);
  const prefetch=targeted && plan.single && (plan.total===null || plan.total>8);
  const initial=await batch([...headers(),...(prefetch?[scalar([{_ref:'layer',_enum:'ordinal',_value:'targetEnum'},...ref])]:[])],6);
  const before=initial.slice(0,6);
  const chosen=identity(before),count=before[2].numberOfLayers,bg=before[3].hasBackgroundLayer;
  if(!Number.isSafeInteger(count)||count<0||count>1000000||typeof bg!=='boolean'||count+(bg?1:0)<1)throw Error('Native selection range unavailable');
  const total=count+(bg?1:0),documentRef=[{_ref:'document',_id:chosen.id}];
  const kindMap=nativeKinds(ps.constants),{mode,depth}=nativeModeDepth(ps.constants,before);
  if(targeted){plan.total=total;plan.single=chosen.ids.length===1;}
  if(!chosen.ids.length){
    const after=await batch(['documentID','targetLayersIDs','mode','depth'].map(property)),last=identity(after);
    if(last.id!==chosen.id || last.ids.length || JSON.stringify(after[2].mode)!==JSON.stringify(before[4].mode) ||
        after[3].depth!==before[5].depth)throw Error('Layer context changed during native read');
    return {session,document_id:chosen.id,layer_ids:[],selection_count:0,kind:'none',types:[],
      background:false,locked:false,same_parent:true,mask:0,read_path:'native-24.2',
      quick_mask:selectionQuickMask(ps.constants,mode,depth,[],[],false,false,false,true)};
  }
  let fallback='';
  // Tiny trees already return fewer records with fewer descriptors. Preserve
  // that bounded fast path rather than making small documents slower.
  if(targeted && total>8 && chosen.ids.length===1){
    const row=prefetch?initial[6]:(await batch([scalar([{_ref:'layer',_id:chosen.ids[0]},...documentRef])],0))[0],section=row?.layerSection?._value;
    if(Number.isInteger(row?.layerID) && row.layerID>0 && row.layerID!==chosen.ids[0])throw Error('Layer context changed during native read');
    const locks=row?.layerLocking,position=row?.itemIndex;
    const root=row && row.layerID===chosen.ids[0] && section==='layerSectionContent' &&
      Number.isInteger(row.parentLayerID) && row.parentLayerID<=0 && row.background===false &&
      Number.isInteger(position) && position>=(bg?2:1) && position<=total &&
      locks && typeof locks.protectAll==='boolean' && typeof locks.protectPosition==='boolean' && kindMap[row.layerKind]!==undefined;
    if(root){
      // Only immediate AM neighbours are needed for an ordinary root layer.
      // A section end above denotes a group sibling; a section start below
      // denotes a group sibling. No partial tree is presented as a full tree.
      const indices=[position<total?position+1:null,position>1?position-1:null];
      const commands=indices.filter(x=>x!==null).map(index=>scalar([{_ref:'layer',_index:index-(bg?1:0)},...documentRef]));
      const neighbours=commands.length?await batch(commands,0):[];
      let offset=0;const adjacent=indices.map(index=>index===null?null:neighbours[offset++]);
      function relation(value,index,above){
        if(index===null)return {nonGroup:false};
        if(!value || value._obj==='error' || value.itemIndex!==index)return null;
        const part=value.layerSection?._value;
        if(above && part==='layerSectionEnd')return {nonGroup:false};
        if(!Number.isInteger(value.layerID)||value.layerID<=0||value.layerID===row.layerID||
           !Number.isInteger(value.parentLayerID)||value.parentLayerID>0)return null;
        if(part==='layerSectionStart' && !above)return {nonGroup:false};
        if(part!=='layerSectionContent' || typeof value.background!=='boolean' ||
           value.background!==(bg && index===1))return null;
        return {nonGroup:true};
      }
      const above=relation(adjacent[0],indices[0],true),below=relation(adjacent[1],indices[1],false);
      if(above && below){
        const selected=scalar([{_ref:'layer',_id:chosen.ids[0]},...documentRef]);
        // Close the bracket with active document/selection identity last.
        const verified=await batch([selected,...commands,...headers().slice(2),...headers().slice(0,2)]);
        const tail=verified.slice(1+commands.length),after=[...tail.slice(4),...tail.slice(0,4)],last=identity(after);
        const equal=(a,b)=>JSON.stringify(a)===JSON.stringify(b);
        if(last.id!==chosen.id || last.ids.join(',')!==chosen.ids.join(',') ||
           !equal(after.slice(2,6),before.slice(2,6)) || !equal(verified[0],row) ||
           !equal(verified.slice(1,1+commands.length),neighbours))throw Error('Layer context changed during native root read');
        const kind=selectionKind(ps.constants.LayerKind,kindMap[row.layerKind],false),locked=locks.protectAll||locks.protectPosition;
        if(kind==='unknown')throw Error('Unsupported native layer kind');
        let mask=2;if(above.nonGroup||below.nonGroup)mask|=1;
        if(!locked){if(position<total)mask|=4;if(position>(bg?2:1))mask|=8;}
        return {session,document_id:chosen.id,layer_ids:chosen.ids,selection_count:1,kind,types:[kind],
          background:false,locked,same_parent:true,mask,
          quick_mask:selectionQuickMask(ps.constants,mode,depth,chosen.ids,[kind],false,locked,false,true),
          read_path:'native-root-scalars',read_scope:'root-single'};
      }
      fallback='uncertain-adjacency';
    }else fallback='structural-or-property';
    // A read-only fallback is permitted only for the same current selection.
    // Cancellation, a superseding menu and identity changes never downgrade.
    const fence=identity(await batch(['documentID','targetLayersIDs'].map(property)));
    if(fence.id!==chosen.id || fence.ids.join(',')!==chosen.ids.join(','))throw Error('Layer context changed before native fallback');
  }
  if(count>4096)throw Error('Native selection range unavailable');
  const [result]=await batch([{_obj:'multiGet',_target:{_ref:documentRef},extendedReference:[
    ['layerID','parentLayerID','itemIndex','layerSection','layerKind','background','layerLocking'],
    {_obj:'layer',index:bg?0:1,count:total}],options:{failOnMissingProperty:false,failOnMissingElement:false},_options:{dialogOptions:'silent'}}]);
  if(!Array.isArray(result.list)||result.list.length!==total)throw Error('Incomplete native selection tree');
  const rows=result.list.slice().sort((a,b)=>b.itemIndex-a.itemIndex),layers=[],map=new Map(),stack=[];
  const k=ps.constants.LayerKind;
  for(let i=0;i<rows.length;i++){
    if(i%16===0)await tick();const row=rows[i],section=row?.layerSection?._value;
    if(!row||row.itemIndex!==total-i)throw Error('Invalid native tree order');
    if(section==='layerSectionEnd'){if(!stack.length)throw Error('Unbalanced native groups');stack.pop();continue;}
    const parent=stack.length?stack[stack.length-1]:null,locks=row.layerLocking;
    if(!['layerSectionContent','layerSectionStart'].includes(section)||!Number.isInteger(row.layerID)||row.layerID<=0||map.has(row.layerID)||
       !Number.isInteger(row.parentLayerID)||(row.parentLayerID>0?row.parentLayerID:null)!==(parent?.id??null)||
       !locks||typeof locks.protectAll!=='boolean'||typeof locks.protectPosition!=='boolean')throw Error('Invalid native layer membership or locks');
    // Background is an explicit, validated role; never infer it from an
    // otherwise unknown numeric kind (nor reject it for kind=12).
    const kind=section==='layerSectionStart'?k.GROUP:row.background===true?k.NORMAL:kindMap[row.layerKind];
    if(kind===undefined)throw Error('Unsupported native layer kind');
    const layer={id:row.layerID,kind,parent,layers:[],isBackgroundLayer:row.background===true,allLocked:locks.protectAll,positionLocked:locks.protectPosition};
    if(layer.isBackgroundLayer && (!bg||parent||i!==rows.length-1))throw Error('Invalid native background');
    (parent?parent.layers:layers).push(layer);map.set(layer.id,layer);if(section==='layerSectionStart')stack.push(layer);
  }
  if(stack.length||!layers.length||(bg!==layers[layers.length-1].isBackgroundLayer)||chosen.ids.some(id=>!map.has(id)))throw Error('Incomplete native selection membership');
  const doc={id:chosen.id,layers,activeLayers:chosen.ids.map(id=>map.get(id)),mode,bitsPerChannel:depth};
  const virtual={app:{documents:[doc],activeDocument:doc},constants:ps.constants};
  const iterator=reader(false,null,virtual);let step;do{step=iterator.next();await tick();}while(!step.done);
  const after=await batch(['documentID','targetLayersIDs','mode','depth'].map(property)),last=identity(after);
  if(last.id!==chosen.id||last.ids.join(',')!==chosen.ids.join(',')||JSON.stringify(after[2].mode)!==JSON.stringify(before[4].mode)||after[3].depth!==before[5].depth)throw Error('Layer context changed during native read');
  return {...step.value,read_path:'native-24.2',...(targeted && total<=8?{read_scope:'bounded-tree'}:{}),...(fallback?{read_fallback:fallback}:{})};
}

function nativeSelectionProperty(name,layer=false) {
  return {_obj:'get',_target:[{_ref:'property',_property:name},
    {_ref:layer?'layer':'document',_enum:'ordinal',_value:'targetEnum'}],_options:{dialogOptions:'silent'}};
}
async function nativeCapture(ps,session) {
  if(await nativeDocumentCount(ps)===0)throw Error('No active document; no operation submitted');
  const property=nativeSelectionProperty;
  const result=await ps.action.batchPlay([property('documentID'),property('targetLayersIDs'),property('layerID',true)],{});
  if(!Array.isArray(result)||result.length!==3||result.some(v=>!v||v._obj==='error'))throw Error('Native target unavailable');
  const id=result[0].documentID,refs=result[1].targetLayersIDs,active=result[2].layerID;
  if(!Number.isInteger(id)||id<=0||!Array.isArray(refs)||!refs.length||refs.some(x=>x?._ref!=='layer'||!Number.isInteger(x._id)||x._id<=0))throw Error('Invalid native target');
  const ids=refs.map(x=>x._id).sort((a,b)=>a-b);
  if(new Set(ids).size!==ids.length||!ids.includes(active))throw Error('Invalid native active layer');
  const after=await ps.action.batchPlay([property('documentID'),property('targetLayersIDs')],{});
  if(after?.[0]?.documentID!==id||!Array.isArray(after[1]?.targetLayersIDs)||after[1].targetLayersIDs.map(x=>x._id).sort((a,b)=>a-b).join(',')!==ids.join(','))throw Error('Target changed during native capture');
  return {session,document_id:id,active_layer_id:active,layer_ids:ids};
}
module.exports={extendedLabelColors,selectionKind,selectionQuickMask,nativeDocumentCount,nativeSelectionContext,nativeCapture,nativeSelectionProperty,idleMiddleSelection};
