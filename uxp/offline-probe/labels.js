// Experimental executor: only fixed-target labels, no arbitrary scripts.
const {extendedLabelColors,selectionKind,selectionQuickMask,nativeSelectionContext,nativeCapture,nativeSelectionProperty,idleMiddleSelection}=require('./src/layer-context.js');
const {validateStyle,createToolStyle}=require('./src/shape-tool-style.js');
const createLayerSearch=require('./src/search.js');
const createLayerView=require('./src/layer-view.js');
const createTabChrome=require('./src/tab-chrome.js');
const createInterfacePreferences=require('./src/interface-preferences.js');
const createTextTools=require('./src/text.js');
const createCanvasReference=require('./src/canvas-reference.js');
const createDimensionTools=require('./src/dimension.js');
const createArrangement=require('./src/arrangement.js');
const {createStabilityFixture,sameDescriptor}=require('./src/core.js');
const createLayerReadDiagnostics=require('./src/layer-read-diagnostics.js');
const {createLayerMove,createCapsActions,createLayerCommand}=require('./src/labels-sort.js');
const createShapePaint=require('./src/shape-gradient.js');
const {createClipboardRoutes,createPaintClipboard,paintClipboardPart,clipboardLayerWritable}=require('./src/clipboard.js');
const createGradientMapProbe=(ps,hostVersion,session,token)=>require('./src/gradient-map-probe.js').createGradientMapProbe(ps,hostVersion,session,token);

module.exports = function createLabels(ps, session, options={}) {
  const nativeSelection=options.nativeSelection===true;
  const extendedColors=extendedLabelColors(ps);
  const layerSearch=createLayerSearch(ps,session,captureSelection);
  const canvasOptions={...options,canvasReference:createCanvasReference(ps,options)};
  const textTools=createTextTools(ps,session,captureSelection,creationTree,canvasOptions);
  const dimensionTools=createDimensionTools(ps,session,captureSelection,{...canvasOptions,readFonts:textTools.fonts});
  const arrangement=createArrangement(ps,session,captureSelection,canvasOptions);
  const layerMove=createLayerMove(ps,session,captureSelection,creationTree);
  const layerView=createLayerView(ps,session,captureSelection,
    options.nativeGradientView===true?capture:captureSelection,options.nativeGradientView===true);
  // A bounded work-planning hint only. Every result still reads and validates
  // current identity/count/locks; this never supplies target capabilities.
  const nativePlan={total:null,single:true};
  const caps=createCapsActions(ps,session,capture,selectionContext,capsTree,captureSelection,nativeSelection,clipboardLayerWritable);
  const shapePaint=createShapePaint(ps,session,capture,selectionContext,options.legacyPreview===true,options.hostVersion);
  const gradientMap=createShapePaint.gradientMap.create(ps,session,options.hostVersion);
  const captureSingleFill=!nativeSelection?capture:null;
  const paintClipboard=createPaintClipboard(ps,session,captureSelection,selectionContext,creationTree,shapePaint,captureSingleFill);
  const {clipboardOptions,clipboardSmartCopy,hasKnownStyleClipboard,clearChoice,rememberClipboardCopy,pasteTextFormat}=
    createClipboardRoutes(ps,session,captureSelection,paintClipboard,caps,setLabel,options.hostVersion,textTools);
  const stability=createStabilityFixture(ps,session,capture,documentTarget);
  const quickCommands=['layer.new','layer.solid','layer.group','adjustment.curves',
    'adjustment.hueSaturation','adjustment.colorBalance','adjustment.blackWhite'];
  const shapeTools=new Map([
    ['tool.rectangle','rectangleTool'],['tool.ellipse','ellipseTool'],['tool.triangle','triangleTool'],
    ['tool.polygon','polygonTool'],['tool.line','lineTool'],['tool.pen','penTool']
  ]);
  const runShapeTool=createToolStyle(ps,shapePaint.toolPaint,[...shapeTools.values()]);
  const executeLayerCommand=createLayerCommand(ps,session,{extendedColors,nativeSelection,capture,selectionContext,
    creationTree,inheritedLabels,quickCommands,shapeTools,selectShapeTool});
  // Scalar lookup hints only, bounded for long sessions. A hint never supplies
  // metadata or membership: its exact ID must match in a NEW sibling collection
  // on every read. Reorder/delete/undo simply fall back to the original scan.
  const positionHints=new Map(),positionHintLimit=2048;
  let lastSinglePosition=null;
  function selectionChanged(){
    const error=Error('Layer context changed during read');
    error.selectionChanged=true;
    return error;
  }
  let nativeHintsRetryAt=0;
  // Modal creation and Caps transactions use topology by default. Cut move
  // can request names and locks. Section ends are structural records.
  async function creationTree(doc,{minimum=1,clipping=false,moveInfo=false,kindThreshold=Infinity}={}) {
    const target=[{_ref:'document',_id:doc.id}];
    const [n,bg]=await ps.action.batchPlay(['numberOfLayers','hasBackgroundLayer'].map(key=>({_obj:'get',
      _target:[{_ref:'property',_property:key},...target],_options:{dialogOptions:'dontDisplay'}})),{});
    const count=n && n.numberOfLayers;
    if(!Number.isInteger(count)||count<0||count>4096)throw Error('Native tree range unavailable');
    if(moveInfo && typeof bg?.hasBackgroundLayer!=='boolean')throw Error('Native background flag unavailable');
    const background=typeof bg?.hasBackgroundLayer==='boolean'?bg.hasBackgroundLayer:!!doc.layers[doc.layers.length-1]?.isBackgroundLayer,first=background?0:1,total=count+(background?1:0);
    if(total<minimum)return null;
    const properties=['layerID','parentLayerID','layerSection','itemIndex'];
    if(total>=kindThreshold)properties.push('layerKind');
    if(clipping)properties.push('group'); // Action Manager's clipping flag, independent of layer section.
    if(moveInfo)properties.push('background','layerLocking','name');
    const [result]=await ps.action.batchPlay([{_obj:'multiGet',_target:{_ref:target},
      extendedReference:[properties,{_obj:'layer',index:first,count:total}],
      options:{failOnMissingProperty:false,failOnMissingElement:false},_options:{dialogOptions:'dontDisplay'}}],{});
    if(!result||!Array.isArray(result.list)||result.list.length!==total)throw Error('Incomplete native tree');
    const records=result.list.slice().sort((a,b)=>(b&&b.itemIndex)-(a&&a.itemIndex));
    const ids=new Set(),groups=new Map(),stack=[],order=[];
    for(let i=0;i<records.length;i++) {
      const row=records[i],section=row && row.layerSection && row.layerSection._value;
      // AM references start at zero when a Background exists; the returned
      // itemIndex is still one-based (including group end records).
      if(!row||row.itemIndex!==total-i)throw Error('Invalid native tree indices');
      if(section==='layerSectionEnd') {
        if(!stack.length)throw Error('Unbalanced native tree');
        stack.pop();continue;
      }
      if(!['layerSectionStart','layerSectionContent'].includes(section)||!Number.isInteger(row.layerID)||row.layerID<=0||ids.has(row.layerID)||
          !Number.isInteger(row.parentLayerID)||(row.parentLayerID>0?row.parentLayerID:null)!==(stack.length?stack[stack.length-1]:null))
        throw Error('Invalid native tree membership');
      if(total>=kindThreshold && (!Number.isSafeInteger(row.layerKind)||row.layerKind<=0))
        throw Error('Native layer kind unavailable');
      if(clipping && typeof row.group!=='boolean')throw Error('Native clipping flag unavailable');
      if(moveInfo){
        const locks=row.layerLocking;
        if(typeof row.name!=='string'||typeof row.background!=='boolean'||
           row.background!==(background && i===total-1)||(row.background && section!=='layerSectionContent')||
           typeof locks?.protectAll!=='boolean'||typeof locks?.protectPosition!=='boolean')
          throw Error('Native move metadata unavailable');
      }
      ids.add(row.layerID);order.push(row.layerID);groups.set(row.layerID,section==='layerSectionStart');
      if(section==='layerSectionStart')stack.push(row.layerID);
    }
    if(stack.length||!order.length)throw Error('Unbalanced native tree');
    return {order,groups,rows:records.filter(row=>row.layerSection._value!=='layerSectionEnd')};
  }
  async function capsTree(doc,options) {
    const tree=await creationTree(doc,options);
    if(!tree)return null;
    // Full fresh tree supplies lookup indices only. The feedback reader still
    // verifies each hint against a fresh DOM collection and exact layer ID.
    const positions=new Map();
    for(const row of tree.rows) {
      const parent=row.parentLayerID>0?row.parentLayerID:null;
      const index=positions.get(parent)||0;positions.set(parent,index+1);
      rememberPosition(doc.id+':'+(parent===null?'root':parent)+':'+row.layerID,index);
    }
    return tree;
  }
  function rememberPosition(key,index) {
    positionHints.delete(key);positionHints.set(key,index);
    if(positionHints.size>positionHintLimit)positionHints.delete(positionHints.keys().next().value);
  }
  // DOM-only, read-only metadata. No batchPlay, executeAsModal, pixels or
  // thumbnails on the menu path. The executor uses this same eligibility rule.
  function selectionContext(quickOnly=false,onPositionMiss=null) {
    const reader=readSelectionContext(quickOnly,onPositionMiss);
    let step;do {step=reader.next();}while(!step.done);
    return step.value;
  }
  // The same reader supplies synchronous transaction validation and cooperative
  // background/menu snapshots. Yield only between completed property reads;
  // retain all original checks, including the final fresh selection identity.
  function* readSelectionContext(quickOnly=false,onPositionMiss=null,host=ps) {
    if (!host.app.documents.length) return {session,document_id:null,layer_ids:[],kind:'none',mask:0};
    const doc=host.app.activeDocument,sourceSelection=doc.activeLayers,selected=[],k=host.constants.LayerKind;
    for(let i=0;i<sourceSelection.length;i++){selected.push(sourceSelection[i]);if(i%4===3)yield;}
    // Even one selected layer can take a long time on PS 24. Give a pending
    // command a chance between expensive groups of host getters. The caller
    // coalesces checkpoints and synchronous readers simply drain the iterator.
    yield;
    // Host-backed DOM getters are costly. Reuse reads only within this one
    // snapshot, never across requests or the final selection identity check.
    // Cross-read position hints are separately revalidated against fresh IDs.
    const properties=new Map(),siblingLists=new Map();
    function read(layer,key) {
      let values=properties.get(layer);
      if(!values) {values=Object.create(null);properties.set(layer,values);}
      if(!Object.prototype.hasOwnProperty.call(values,key))values[key]=layer[key];
      return values[key];
    }
    function* siblings(parent) {
      if(!siblingLists.has(parent)) {
        const source=parent?read(parent,'layers'):doc.layers;
        // This fresh Photoshop Layers collection captures the ordered sibling
        // IDs. Indexing constructs a host-backed Layer, so materialize only
        // the indices required by membership, adjacency and edge checks.
        // The source and objects live for this snapshot only, never across
        // requests; every selected member and the final identity are verified.
        const count=source.length,objects=new Map();
        // Tiny lists and large selections keep the original host-read path:
        // materialization has little avoidable cost in those cases.
        const eager=count<=8 || selected.length>count/2?[]:null;
        if(eager)for(let i=0;i<count;i++){eager.push(source[i]);if(i%4===3)yield;}
        const at=index=>{
          if(eager)return eager[index];
          if(!objects.has(index))objects.set(index,source[index]);
          return objects.get(index);
        };
        const prefix=doc.id+':'+(parent?read(parent,'id'):'root')+':';
        siblingLists.set(parent,{prefix,length:count,at,original:!!eager,raw:eager,
          parentId:parent?read(parent,'id'):null,
          idAt(index) {
            const id=read(at(index),'id');rememberPosition(prefix+id,index);return id;
          },
          hintedIndex(id) {
            const index=positionHints.get(prefix+id);
            return Number.isInteger(index) && index>=0 && index<count && this.idAt(index)===id?index:-1;
          },
          findIndex(predicate){for(let i=0;i<count;i++)if(predicate(at(i)))return i;return -1;}});
      }
      return siblingLists.get(parent);
    }
    function* singlePosition(order,id) {
      if(order.original){for(let i=0;i<order.length;i++){
        if(read(order.at(i),'id')===id)return i;if(i%4===3)yield;
      }return -1;}
      if(!order.length)return -1;
      const hinted=order.hintedIndex(id);if(hinted>=0)return hinted;
      if(order.idAt(0)===id)return 0;
      // Native make inserts above the selected layer. A new ID has no
      // position hint yet, but often occupies the same index. Verify the
      // candidate in this fresh collection before skipping the full lookup.
      const prior=lastSinglePosition;
      if(prior && prior.prefix===order.prefix &&
          order.length>prior.count && order.idAt(prior.index)===id)return prior.index;
      const last=order.length-1,edge=order.at(last);
      if(order.idAt(last)===id)return last;
      if(last>0 && read(edge,'isBackgroundLayer') && order.idAt(last-1)===id)return last-1;
      positionMiss(order);
      for(let i=0;i<order.length;i++){
        if(order.idAt(i)===id)return i;if(i%4===3)yield;
      }
      return -1;
    }
    function positionMiss(order) {
      if(onPositionMiss && order.length>=32)onPositionMiss({session,document_id:doc.id,
        layer_ids:ids,parent_id:order.parentId,sibling_count:order.length});
    }
    function layerKind(layer) {
      const background=read(layer,'isBackgroundLayer');
      return selectionKind(k,background?undefined:read(layer,'kind'),background);
    }
    const kinds=[];
    for(let i=0;i<selected.length;i++) {kinds.push(layerKind(selected[i]));if(i%4===3)yield;}
    yield;
    const ids=[];for(let i=0;i<selected.length;i++){ids.push(read(selected[i],'id'));if(i%4===3)yield;}
    ids.sort((a,b)=>a-b);const background=kinds.includes('background');
    const parents=[];
    for(let i=0;i<selected.length;i++) {parents.push(read(selected[i],'parent'));if(i%4===3)yield;}
    yield;
    const parentIds=parents.map(parent=>parent?read(parent,'id'):null);
    // Reuse the selection read. A selected group represents itself, never
    // every ancestor. A root layer contributes no group.
    const collapseIds=[...new Set(kinds.map((kind,i)=>kind==='group'?read(selected[i],'id'):parentIds[i])
      .filter(id=>Number.isSafeInteger(id)&&id>0))].sort((a,b)=>a-b);
    const sameParent=parentIds.every(id=>id===parentIds[0]);
    let locked=false,parentLocked=false;
    for(const layer of selected) {
      for(let node=layer,depth=0;node && depth<=64;node=read(node,'parent'),depth++) {
        const allLocked=read(node,'allLocked');
        if(depth<64 && (allLocked || read(node,'positionLocked')))locked=true;
        if(depth>0 && allLocked)parentLocked=true;
        yield;
      }
    }
    let mask=0,singleIndex;
    if(!quickOnly && selected.length && !kinds.includes('unknown')) {
      if(!background)mask|=2;
      if(selected.length===1) {
        const active=selected[0],order=yield* siblings(parents[0]);
        if(read(active,'kind')===k.GROUP) {if(read(active,'layers').length)mask|=1;}
        else {
          const index=yield* singlePosition(order,ids[0]);
          singleIndex=index;
          if(index>=0 && ((index>0 && read(order.at(index-1),'kind')!==k.GROUP) ||
              (index+1<order.length && read(order.at(index+1),'kind')!==k.GROUP)))mask|=1;
        }
      }
      if(!background && !locked && sameParent) {
        const order=yield* siblings(parents[0]),selectedIds=new Set(ids);
        // Photoshop sibling IDs are unique. A single ordinary layer was
        // already located for adjacency above; do not read every remaining
        // sibling ID again just to establish membership. Groups/multi-select
        // still establish membership, stopping once every selected ID is found.
        if(!order.original && singleIndex===undefined && ids.length===1)singleIndex=yield* singlePosition(order,ids[0]);
        let chosenCount=singleIndex===undefined?0:(singleIndex<0?0:1);
        if(order.original){chosenCount=0;for(let i=0;i<order.length;i++){
          if(selectedIds.has(read(order.at(i),'id')))chosenCount++;if(i%4===3)yield;
        }}
        else if(singleIndex===undefined && order.length) {
          const found=new Set(),first=order.idAt(0),last=order.idAt(order.length-1);
          if(selectedIds.has(first))found.add(first);
          if(selectedIds.has(last))found.add(last);
          for(let i=0;i<ids.length;i++){
            const id=ids[i];if(!found.has(id) && order.hintedIndex(id)>=0)found.add(id);if(i%4===3)yield;
          }
          if(found.size<ids.length)positionMiss(order);
          const reverse=selectedIds.has(last) && !selectedIds.has(first);
          for(let i=reverse?order.length-1:0;found.size<ids.length && i>=0 && i<order.length;i+=reverse?-1:1) {
            const id=order.idAt(i);if(selectedIds.has(id))found.add(id);
            if(i%4===3)yield;
          }
          chosenCount=found.size;
        }
        if(chosenCount===ids.length) {
          // To establish an edge, stop at the first unselected non-background
          // layer. There is no need to query every sibling's expensive
          // isBackgroundLayer getter; unusual background positions still work.
          function* atEdge(bottom) {
            let count=0;
            for(let i=bottom?order.length-1:0;i>=0 && i<order.length;i+=bottom?-1:1) {
              const layer=order.at(i);
              if(selectedIds.has(read(layer,'id'))) {if(++count===ids.length)return true;}
              else if(!read(layer,'isBackgroundLayer'))return false;
              if(i%4===3)yield;
            }
            return false;
          }
          if(!(yield* atEdge(false)))mask|=4;
          if(!(yield* atEdge(true)))mask|=8;
        }
      }
    }
    yield;
    if(host.app.activeDocument.id!==doc.id || Array.from(doc.activeLayers,l=>l.id).sort((a,b)=>a-b).join(',')!==ids.join(','))
      throw selectionChanged();
    const quickMask=selectionQuickMask(host.constants,doc.mode,doc.bitsPerChannel,ids,kinds,background,locked,parentLocked,sameParent);
    if(host===ps && !quickOnly){
      const order=siblingLists.get(parents[0]);
      lastSinglePosition=order && !order.original && singleIndex>0?
        {prefix:order.prefix,count:order.length,index:singleIndex}:null;
    }
    return {session,document_id:doc.id,layer_ids:ids,selection_count:ids.length,
      kind:kinds.every(kind=>kind===kinds[0])?(kinds[0] || 'none'):'mixed',
      types:[...new Set(kinds)],background,locked,same_parent:sameParent,mask,quick_mask:quickMask,
      ...(collapseIds.length?{collapse_group_ids:collapseIds}:{}),
      ...(options.gradientMapCommit && selected.length===1 && !locked && !background && k.GRADIENTMAP!==undefined &&
        read(selected[0],'kind')===k.GRADIENTMAP && doc.mode===host.constants.DocumentMode.RGB &&
        doc.bitsPerChannel===host.constants.BitsPerChannelType.EIGHT?{gradient_map:true}:{})};
  }
  async function selectionContextFresh(checkpoint=null) {
    if(nativeSelection)return nativeSelectionContext(ps,session,readSelectionContext,checkpoint,true,nativePlan);
    async function read(onMiss=null) {
      if(!checkpoint)return selectionContext(false,onMiss);
      await checkpoint();
      const reader=readSelectionContext(false,onMiss);
      let step;do {step=reader.next();await checkpoint();}while(!step.done);
      return step.value;
    }
    // Warm hints, small lists, edges and majority selections keep the original
    // synchronous DOM path. Only a genuine large-list miss requests native IDs.
    if(Date.now()<nativeHintsRetryAt)return read();
    let missing;const miss={};
    try {return await read(value=>{missing=value;throw miss;});}
    catch(error) {if(error!==miss)throw error;}
    let hints=[];
    try {
      const target=[{_ref:'document',_id:missing.document_id}];
      const [size]=await ps.action.batchPlay([{_obj:'get',_target:[
        {_ref:'property',_property:'numberOfLayers'},...target],_options:{dialogOptions:'dontDisplay'}}],{});
      // Bound native work before asking for the list, including group markers.
      // Unsupported, malformed or huge documents safely use the original scan.
      const count=size && size.numberOfLayers;
      if(Number.isInteger(count) && count>0 && count<=4096) {
        const [result]=await ps.action.batchPlay([{_obj:'multiGet',_target:{_ref:target},
          extendedReference:[['layerID','parentLayerID','layerSection','itemIndex'],{_obj:'layer',index:1,count}],
          options:{failOnMissingProperty:false,failOnMissingElement:false},_options:{dialogOptions:'dontDisplay'}}],{});
        if(!result || !Array.isArray(result.list) || result.list.length>4096)throw Error('Native position hints unavailable');
        const rows=[],seenIds=new Set(),seenIndices=new Set();
        for(const row of result.list) {
          const section=row && row.layerSection && row.layerSection._value;
          if(section==='layerSectionEnd')continue;
          if(!row || !['layerSectionContent','layerSectionStart'].includes(section) ||
              !Number.isInteger(row.layerID) || row.layerID<=0 || !Number.isInteger(row.parentLayerID) ||
              !Number.isInteger(row.itemIndex) || row.itemIndex<=0 || seenIds.has(row.layerID) || seenIndices.has(row.itemIndex))
            throw Error('Incomplete native position hints');
          seenIds.add(row.layerID);seenIndices.add(row.itemIndex);
          if((row.parentLayerID>0?row.parentLayerID:null)===missing.parent_id)rows.push(row);
        }
        rows.sort((a,b)=>b.itemIndex-a.itemIndex);
        if(rows.length<=missing.sibling_count)hints=rows.map((row,index)=>[row.layerID,index]);
      }
    } catch(_) {nativeHintsRetryAt=Date.now()+5000;}
    // Async read completion may follow a user selection/document change.
    // Never refresh old capabilities or apply hints to a different identity.
    if(!selectionMatches(missing))throw selectionChanged();
    const prefix=missing.document_id+':'+(missing.parent_id===null?'root':missing.parent_id)+':';
    for(const [id,index] of hints)rememberPosition(prefix+id,index);
    // Large lists can exceed the LRU capacity; retain selected hints last.
    const selectedIds=new Set(missing.layer_ids);
    for(const [id,index] of hints)if(selectedIds.has(id))rememberPosition(prefix+id,index);
    // Fetch NEW DOM objects/properties after the await. Native values are only
    // candidate indices: hintedIndex still verifies each exact fresh DOM ID.
    return read();
  }
  async function capture() {
    if(nativeSelection)return nativeCapture(ps,session);
    if (!ps.app.documents.length) throw Error('No document');
    const doc = ps.app.activeDocument;
    const ids = doc.activeLayers.map(layer => layer.id).sort((a,b)=>a-b);
    if(ids.length===1) {
      // A single selected layer is necessarily the active layer. Keep the
      // fresh document/selection readback, avoid a host batchPlay round trip.
      if(ps.app.activeDocument.id!==doc.id || doc.activeLayers.map(layer=>layer.id).join(',')!==ids.join(','))
        throw Error('Target changed or no selected layers');
      return {session,document_id:doc.id,active_layer_id:ids[0],layer_ids:ids};
    }
    const [active] = await ps.action.batchPlay([{_obj:'get',_target:[
      {_ref:'property',_property:'layerID'},{_ref:'layer',_enum:'ordinal',_value:'targetEnum'}]}], {});
    if (ps.app.activeDocument.id !== doc.id || !ids.length || !ids.includes(active.layerID))
      throw Error('Target changed or no selected layers');
    return {session, document_id:doc.id, active_layer_id:active.layerID, layer_ids:ids};
  }
  async function captureSelection() {
    if(nativeSelection)return nativeCapture(ps,session);
    if(!ps.app.documents.length)throw Error('No document');
    const doc=ps.app.activeDocument;
    if(doc.activeLayers.length<8)return capture();
    try {
      const [chosen,active]=await ps.action.batchPlay([
        {_obj:'get',_target:[{_ref:'property',_property:'targetLayersIDs'},{_ref:'document',_id:doc.id}],_options:{dialogOptions:'dontDisplay'}},
        {_obj:'get',_target:[{_ref:'property',_property:'layerID'},{_ref:'layer',_enum:'ordinal',_value:'targetEnum'}],_options:{dialogOptions:'dontDisplay'}}
      ],{});
      const refs=chosen?.targetLayersIDs;
      if(!Array.isArray(refs) || !refs.length || refs.some(v=>v?._ref!=='layer' || !Number.isInteger(v._id) || v._id<=0))throw Error('Native selection unavailable');
      const ids=refs.map(v=>v._id).sort((a,b)=>a-b);
      if(new Set(ids).size!==ids.length || ids.length!==doc.activeLayers.length || !ids.includes(active?.layerID) || ps.app.activeDocument.id!==doc.id)throw Error('Native selection identity invalid');
      return {session,document_id:doc.id,active_layer_id:active.layerID,layer_ids:ids};
    } catch(_) {return capture();} // Read-only compatibility fallback, never a write retry.
  }
  const captureKnownStyleTarget=()=>captureCheckedTarget('剪贴板');
  // The group shortcut only needs five ID properties. Keep these together
  // without queuing a second Photoshop turn behind a pending redraw. Other
  // commands, including smart paste, keep their own scheduling.
  const captureGroupTarget=async(compact=false)=>
    (await captureCheckedTarget('图层组',compact?{synchronousExecution:true}:{})).target;
  // This Boolean only skips a redundant background scan. It cannot supply a
  // write target. The command itself always uses the full five-property bind.
  async function groupSelectionUnchanged(previous) {
    if(previous?.session!==session || !previous.layer_ids?.length)return false;
    const [doc,selection]=await ps.action.batchPlay([
      nativeSelectionProperty('documentID'),nativeSelectionProperty('targetLayersIDs')
    ],{synchronousExecution:true});
    const refs=selection?.targetLayersIDs;
    if(doc?._obj==='error' || selection?._obj==='error' || doc?.documentID!==previous.document_id ||
       !Array.isArray(refs) || refs.length!==previous.layer_ids.length)return false;
    const remaining=new Set(previous.layer_ids);
    return refs.every(ref=>ref?._ref==='layer' && remaining.delete(ref._id)) && remaining.size===0;
  }
  async function captureCheckedTarget(operation,options={}) {
    // Repeat the document and selection on either side of the active layer
    // within this one host batch. The modal still checks the full target.
    const property=nativeSelectionProperty;
    const values=await ps.action.batchPlay([property('documentID'),property('targetLayersIDs'),
      property('layerID',true),property('targetLayersIDs'),property('documentID')],options);
    const [firstDoc,firstSelection,active,lastSelection,lastDoc]=Array.isArray(values)?values:[];
    function readID(row,key) {
      const value=row?._obj==='error'?undefined:row?.[key];
      if(value===undefined)return null;
      if(!Number.isSafeInteger(value) || value<=0)throw Error(operation+'目标身份无效');
      return value;
    }
    function readIDs(row) {
      const refs=row?._obj==='error'?undefined:row?.targetLayersIDs;
      if(refs===undefined)return null;
      if(!Array.isArray(refs) || refs.some(ref=>ref?._ref!=='layer' || !Number.isSafeInteger(ref._id) || ref._id<=0))
        throw Error(operation+'选区身份无效');
      const ids=refs.map(ref=>ref._id).sort((a,b)=>a-b);
      if(new Set(ids).size!==ids.length)throw Error(operation+'选区身份无效');
      return ids;
    }
    const beforeDoc=readID(firstDoc,'documentID'),afterDoc=readID(lastDoc,'documentID');
    const beforeIDs=readIDs(firstSelection),afterIDs=readIDs(lastSelection),activeID=readID(active,'layerID');
    const documentID=beforeDoc??afterDoc,ids=beforeIDs??afterIDs;
    if(beforeDoc && afterDoc && beforeDoc!==afterDoc || beforeIDs && afterIDs && !sameDescriptor(beforeIDs,afterIDs) ||
        ids && activeID && !ids.includes(activeID))throw Error(operation+'目标已改变');
    if(ids && !ids.length)throw Error('没有选中图层');
    if(beforeDoc && afterDoc && beforeIDs && afterIDs && activeID)
      return {target:{session,document_id:documentID,active_layer_id:activeID,layer_ids:ids},binding:'native-am'};

    // Unsupported descriptor properties can fall back, but any identity we
    // did obtain remains binding. Never turn an observed change into a retry.
    const target=await captureSelection();
    if(documentID && target.document_id!==documentID || activeID && target.active_layer_id!==activeID ||
        ids && !sameDescriptor(target.layer_ids,ids))throw Error(operation+'目标已改变');
    return {target,binding:'compatibility'};
  }
  function selectionMatches(value) {
    if(!value || value.session!==session || !Array.isArray(value.layer_ids) || !ps.app.documents.length)return false;
    const doc=ps.app.activeDocument;
    const ids=Array.from(doc.activeLayers,l=>l.id).sort((a,b)=>a-b);
    return ps.app.activeDocument.id===doc.id && doc.id===value.document_id && ids.join(',')===value.layer_ids.join(',');
  }
  async function inheritedLabels(actual,host=ps) {
    const doc=host.app.activeDocument,selected=Array.from(doc.activeLayers),known=new Map();
    if(doc.id!==actual.document_id || selected.map(l=>l.id).sort((a,b)=>a-b).join(',')!==actual.layer_ids.join(','))
      throw Error('Label inheritance target changed');
    let inherited=0;
    for(const layer of selected) {
      let parent=layer.parent,colored=false;const path=[],seen=new Set();
      while(parent) {
        const id=parent.id;
        if(!Number.isInteger(id)||id<=0||seen.has(id))throw Error('Invalid label parent chain');
        seen.add(id);
        if(known.has(id)){colored=known.get(id);break;}
        const result=await host.action.batchPlay([{_obj:'get',_target:[{_ref:'property',_property:'color'},
          {_ref:'layer',_id:id},{_ref:'document',_id:doc.id}],_options:{dialogOptions:'dontDisplay'}}],{});
        const value=result?.[0]?.color?._value;
        if(!Array.isArray(result) || result.length!==1 || result[0]?._obj==='error' || typeof value!=='string' || !value)
          throw Error('Parent label readback unavailable');
        path.push(id);
        if(value!=='none'){colored=true;break;}
        parent=parent.parent;
      }
      for(const id of path)known.set(id,colored);
      if(colored)inherited++;
    }
    if(!selectionMatches(actual))throw Error('Label inheritance target changed');
    return inherited;
  }
  async function setLabel(request,previewIO=null,deferFillFeedback=false) {
    if(request.command==='layer.arrange')return arrangement.apply(request);
    if(request.command==='dimension.apply')return dimensionTools.apply(request);
    if(request.command==='text.replace'||request.command==='text.proof')return textTools.replace(request);
    if(request.command==='text.split')return textTools.split(request);
    if(request.command==='layer.moveToTarget')return layerMove.execute(request);
    if(request.command==='layer.focus')return layerSearch.focus(request);
    if(request.command==='layer.frame')return layerView.frame(request,previewIO);
    if(request.command==='gradient.restoreTool')return layerView.restoreTool(request);
    if(request.command==='layer.thumbnail')throw Error('非静默缩略图已停用，未提交操作');
    if(request.command==='stability.internal')return stability.execute(request,setLabel);
    const part=paintClipboardPart(request.command);
    if(request.command==='copyStyle' || part && request.command.startsWith('shape.copy')){
      clearChoice();
      const result=await (part?paintClipboard:caps).execute(request);
      rememberClipboardCopy(request.command,result);
      return result;
    }
    if(part || request.command==='gradient.pasteLayers')return paintClipboard.execute(request,deferFillFeedback);
    if(request.command==='pasteStyle'){
      const textPaste=pasteTextFormat(request);
      if(textPaste)return textPaste;
    }
    if(caps.commands.includes(request.command))return caps.execute(request);
    if(request.command==='gradient.effect')return shapePaint.applyEffect(request,previewIO?.reportEffectWriteMismatch);
    if(request.command==='shape.paint' || request.command==='shape.preview')return shapePaint.apply(request,previewIO);
    return executeLayerCommand(request);
  }
  async function selectShapeTool(request,expected,tool) {
    const started=Date.now(),timings={};
    async function checkTarget() {
      if(Date.now()>request.expires_at_ms)throw Error('Cancelled or expired');
      if(Array.isArray(expected.layer_ids) && expected.layer_ids.length===0){
        if(expected.active_layer_id!==null || !selectionMatches(expected))
          throw Error('Document or layer target changed');
      }else if(expected.layer_ids?.length===1){
        if(expected.active_layer_id!==expected.layer_ids[0] || !selectionMatches(expected))
          throw Error('Document or layer target changed');
      }else{
        const actual=await captureSelection();
        if(actual.document_id!==expected.document_id || actual.active_layer_id!==expected.active_layer_id ||
            !Array.isArray(expected.layer_ids) || actual.layer_ids.join(',')!==expected.layer_ids.join(','))
          throw Error('Document or layer target changed');
      }
    }
    const style=request.tool_style===undefined?null:validateStyle(request.tool_style,shapePaint.toolPaint);
    // A plain tool selection never changes the current tool's defaults.
    if(!style && !request.inspect_tool && !request.cancel_tool && tool!=='penTool' && ps.app.currentTool.id===tool){
      await checkTarget();
      return {verified:true,tool,already_active:true,timings_ms:{target_ms:Date.now()-started}};
    }
    // Some hosts wrap errors thrown across executeAsModal and discard custom
    // properties. Preserve unknown restoration outcomes across that boundary.
    let pending;
    const result=await ps.core.executeAsModal(async context=>{
      const entered=Date.now();
      timings.modal_wait_ms=entered-started;
      const check=async verifyDetached=>{
        if(context.isCancelled)throw Error('Cancelled or expired');
        if(verifyDetached)verifyDetached();
        else await checkTarget();
        if(context.isCancelled || Date.now()>request.expires_at_ms)throw Error('Cancelled or expired');
      };
      await check();
      const selectedAt=Date.now();
      timings.target_ms=selectedAt-entered;
      try {
        const extra=await runShapeTool(request,tool,check);
        timings.select_ms=Date.now()-selectedAt;
        timings.readback_ms=0;
        return {verified:true,tool,...extra,timings_ms:timings};
      }catch(error){
        if(error.resultUnknown)pending=error;
        throw error;
      }
    },{commandName:'Menu shape tool',timeOut:0,interactive:true}).catch(error=>{throw pending || error;});
    timings.modal_exit_ms=Date.now()-started-timings.modal_wait_ms-timings.target_ms-timings.select_ms-timings.readback_ms;
    return result;
  }
  function documentTarget() {
    return {session, document_ids:Array.from(ps.app.documents,d=>d.id).sort((a,b)=>a-b),
      active_document_id:ps.app.documents.length?ps.app.activeDocument.id:null};
  }
  async function createDocument(request) {
    const preset=request.preset,expected=request.target;
    const units=['pixelsUnit','millimetersUnit','centimetersUnit','inchesUnit','pointsUnit','picasUnit'];
    if (!expected || expected.session!==session || !Array.isArray(expected.document_ids)) throw Error('Plugin session changed');
    if (!preset || !units.includes(preset.units) || !['width','height'].every(k=>
        Number.isFinite(preset[k]) && preset[k]>0 && preset[k]<=300000) || JSON.stringify(preset).length>3000)
      throw Error('Invalid recent document preset');
    return ps.core.executeAsModal(async context=>{
      const actual=documentTarget();
      if(context.isCancelled || Date.now()>request.expires_at_ms)throw Error('Cancelled or expired');
      if(actual.document_ids.join(',')!==expected.document_ids.join(',') || actual.active_document_id!==expected.active_document_id)
        throw Error('Document target changed');
      let created;
      try {
        // Pass PS's own preset JSON intact. This preserves physical units,
        // symbolic print defaults, profiles, artboards and guide settings.
        created=await ps.app.createDocument({presetJSON:JSON.stringify(preset)});
        if(!created || !Number.isInteger(created.id))throw Error('New document result unavailable');
        return {document_id:created.id,name:created.title,width:created.width,height:created.height,
          resolution:created.resolution,verified:true};
      } catch(error) {
        // Never close a pre-existing/user document or replay an uncertain make.
        const added=Array.from(ps.app.documents).filter(d=>!actual.document_ids.includes(d.id));
        if(added.length===1) {
          try {await added[0].closeWithoutSaving();}
          catch(_) {error.resultUnknown=true;}
        } else if(added.length)error.resultUnknown=true;
        throw error;
      }
    },{commandName:'Menu recent document',timeOut:0});
  }
  const interfacePreferences=createInterfacePreferences(ps);
  const tabChrome=createTabChrome(ps);
  const {feedbackReadComparison,styleReadComparison,labelInheritanceComparison,nativeReadComparison}=
    createLayerReadDiagnostics(ps,session,{stability,capture,selectionContext,readSelectionContext,nativePlan,inheritedLabels});
  return {createGradientMapProbe:token=>createGradientMapProbe(ps,options.hostVersion,session,token),gradientMap,
    groupEvent:caps.groupEvent,observeGroups:caps.observeGroups,
    groupSelectionUnchanged,
    idleMiddleSelection:(previous,checkpoint,activity)=>idleMiddleSelection(ps,session,previous,checkpoint,activity),
    inspectArrangement:arrangement.inspect,readArrangementCanvas:arrangement.canvas,
    toolPatterns:shapePaint.toolPaint?.patterns,isShapeTool:command=>shapeTools.has(command),extendedLabelColors:extendedColors,isolationID:layerView.isolationID,inspectLayerView:layerView.inspect,inspectGradientView:layerView.gradient,restoreTabChrome:tabChrome.restoreTabChrome,clipboardOptions,clipboardSmartCopy,hasKnownStyleClipboard,captureKnownStyleTarget,captureGroupTarget,inspectLayerMove:layerMove.inspect,readText:textTools.read,readTextCanvas:textTools.canvas,readTextFonts:textTools.fonts,observeTextSource:textTools.menuSource,inspectDimension:dimensionTools.inspect,readDimensionCanvas:dimensionTools.canvas,searchLayers:layerSearch.search,previewLayer:layerSearch.preview,styleReadComparison,labelInheritanceComparison,feedbackReadComparison,nativeReadComparison,selectionContextNative:(checkpoint,full=false)=>nativeSelectionContext(ps,session,readSelectionContext,checkpoint,!full,nativePlan),stability,capture,captureSelection,setLabel,documentTarget,createDocument,selectionContext,selectionContextFresh,selectionMatches,interfacePreferences,observeShape:async(...args)=>{
    if(!nativeSelection)return shapePaint.observe(...args);
    // Only explicit optional editor reads enter a short read-only modal scope.
    // Idle selection polling uses batchPlay and never occupies modal execution.
    return ps.core.executeAsModal(context=>{if(context.isCancelled)throw Error("Read cancelled");return shapePaint.observe(...args);},{commandName:"Read menu color",timeOut:0});
  },
    paintClipboardAvailable:paintClipboard.available,observeEffectGradient:shapePaint.observeEffect,
    gradientInvitation:shapePaint.gradientInvitation,gradientStyleEligible:shapePaint.gradientStyleEligible,
    prepareLegacyShape:shapePaint.prepareLegacy,finishLegacyShape:shapePaint.finishLegacy,
    prepareLegacyText:textTools.prepareObject,finishLegacyText:textTools.finishObject};
};
