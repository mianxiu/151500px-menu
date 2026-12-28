const {sameDescriptor,documentLayerCount,readLayerEffects}=require('./core.js');
const {nativeSelectionProperty}=require('./layer-context.js');

// One mark per Photoshop session. Only selecting destination layers can
// change the selection without invalidating the original move.
function createMoveGuard(ps) {
  let mark=null;
  const clear=()=>{mark=null;};
  function event(name,descriptor) {
    if(!mark)return;
    // Photoshop also announces our own executeAsModal and selection commands.
    if(name==='modalStateChanged')return;
    if(name==='select'){
      const ref=descriptor?._target?.[0]?._ref;
      if(!ref || ref==='layer')return;
    }
    clear();
  }
  function tool(name,modal) {
    if(mark && ((modal && !mark.committing) || (mark.tool && mark.tool!==name)))clear();
  }
  function current() {
    if(!mark)return null;
    try {
      const doc=ps.app.activeDocument;
      if(doc?.id===mark.doc && doc.activeHistoryState?.id===mark.history)return mark.id;
    } catch(_) {}
    clear();return null;
  }
  async function check(id) {
    if(!id || current()!==id)throw Error('剪切标记已取消');
    const active=await ps.core.getActiveTool();
    const name=active?.classID ?? active?.classId;
    if(current()!==id || typeof name!=='string' || !name || active.isModal!==false || mark.tool && name!==mark.tool){
      clear();throw Error('工具或文档已改变，剪切标记已取消');
    }
    mark.tool=name;
  }
  async function inspect(request,read) {
    const query=request.layer_move;
    if(query.mode==='mark'){
      clear();
      const doc=ps.app.activeDocument,history=doc.activeHistoryState?.id;
      if(!Number.isSafeInteger(history))throw Error('无法确认剪切时的文档历史');
      mark={id:request.id,doc:doc.id,history,tool:null};
    }
    const id=query.mode==='mark'?request.id:query.marker;
    if(!id || current()!==id)return {cancelled:true};
    try {
      if(query.mode==='mark')await check(id);
      const result=await read(query);
      if(current()!==id)return {cancelled:true};
      if(query.mode==='mark')mark.sources=result.source_ids.slice();
      return {...result,marker:id,marked_at_ms:Date.now()};
    } catch(error){clear();throw error;}
  }
  async function execute(request,write) {
    const id=request.move_marker;
    await check(id);
    if(!mark || !mark.sources || JSON.stringify(mark.sources)!==JSON.stringify(request.move?.source_ids))
      throw Error('剪切来源已改变');
    mark.committing=true;
    try {
      return await write({...request,consumeMove:()=>{
        if(current()!==id)throw Error('执行前已取消剪切移动');
        clear();
      }});
    } finally {clear();}
  }
  return {inspect,execute,current,event,tool,clear};
}

function createLayerMove(ps,session,capture,readNativeTree) {
  const valid=ids=>Array.isArray(ids) && ids.length>0 && ids.length<=512 &&
    ids.every(id=>Number.isSafeInteger(id) && id>0) && new Set(ids).size===ids.length;
  const same=(a,b)=>JSON.stringify(a)===JSON.stringify(b);
  const matches=(a,b)=>a && b && a.session===session && b.session===session &&
    a.document_id===b.document_id && a.active_layer_id===b.active_layer_id && same(a.layer_ids,b.layer_ids);

  function domSnapshot(doc,checkClipping) {
    const byId=new Map(),children=new Map();
    function walk(layers,parent) {
      const siblings=[];children.set(parent,siblings);
      for(const layer of layers){
        const id=layer.id;
        if(!Number.isSafeInteger(id) || id<=0 || byId.has(id))throw Error('图层树身份无效');
        byId.set(id,{id,parent,layer,clipped:checkClipping?layer.isClippingMask:undefined});siblings.push(id);
        if(layer.kind===ps.constants.LayerKind.GROUP)walk(layer.layers,id);
      }
    }
    walk(doc.layers,null);
    return {byId,children};
  }

  async function snapshot(doc,{minimum=32,clipping=false,preferNative=true,moveInfo=false}={}) {
    let native;
    if(preferNative)try{native=await readNativeTree(doc,{minimum,clipping,moveInfo});}catch(_){}
    if(!native)return domSnapshot(doc,clipping);
    const byId=new Map(),children=new Map([[null,[]]]);
    for(const row of native.rows){
      const id=row.layerID,parent=row.parentLayerID>0?row.parentLayerID:null,siblings=children.get(parent);
      const info=moveInfo?{isBackgroundLayer:row.background,allLocked:row.layerLocking.protectAll,
        positionLocked:row.layerLocking.protectPosition,name:row.name}:null;
      byId.set(id,{id,parent,index:siblings.length,clipped:row.group,info});
      siblings.push(id);
      if(native.groups.get(id))children.set(id,[]);
    }
    return {byId,children,native:true};
  }

  function plan(doc,tree,sourceIds,target) {
    const collections=new Map();
    function resolve(entry) {
      if(entry.layer)return entry.layer;
      if(!collections.has(entry.parent)){
        const owner=entry.parent===null?doc:resolve(tree.byId.get(entry.parent));
        const layers=owner.layers;
        if(layers?.length!==tree.children.get(entry.parent).length)throw Error('移动前图层树已改变');
        collections.set(entry.parent,layers);
      }
      const layer=collections.get(entry.parent)[entry.index];
      if(layer?.id!==entry.id)throw Error('移动前图层树已改变');
      entry.layer=layer;
      return layer;
    }
    const attributes=entry=>entry.info??resolve(entry);
    if(!valid(sourceIds) || !valid(target.layer_ids))throw Error('图层选择数量或身份无效');
    const selected=new Set(sourceIds),roots=[];
    for(const id of selected)if(!tree.byId.has(id))throw Error('标记图层已删除');
    for(const entry of tree.byId.values()){
      if(!selected.has(entry.id))continue;
      let nested=false;
      for(let at=entry;at;at=tree.byId.get(at.parent)){
        const layer=attributes(at);
        if(layer.isBackgroundLayer || layer.allLocked || layer.positionLocked)
          throw Error('请先解锁标记图层及父组，背景图层无法移动');
        if(at!==entry && selected.has(at.id))nested=true;
      }
      if(!nested)roots.push(entry);
    }
    const targets=target.layer_ids.map(id=>tree.byId.get(id));
    if(targets.some(e=>!e))throw Error('目标图层已删除');
    const parent=targets[0].parent;
    let reason=targets.some(e=>e.parent!==parent)?'请选择同一父组内的目标图层':'';
    for(const entry of targets)for(let at=entry;at;at=tree.byId.get(at.parent)){
      const layer=attributes(at);
      if(selected.has(at.id))reason='不能移动到自身或其子树内';
      if(at!==entry && (layer.allLocked || layer.positionLocked))reason='目标父组已锁定';
    }
    const targetSet=new Set(target.layer_ids);
    const ordered=tree.children.get(parent).filter(id=>targetSet.has(id));
    const top=tree.byId.get(ordered[0]),bottom=tree.byId.get(ordered.at(-1));
    const afterReason=reason || (attributes(bottom).isBackgroundLayer?'不能移动到背景层下方':'');
    return {roots,parent,top,bottom,resolve,info:{source_ids:roots.map(e=>e.id),target,
      target_name:String(attributes(top).name || '').slice(0,100),can_before:!reason,can_after:!afterReason,
      reason_before:reason,reason_after:afterReason}};
  }

  async function inspect(query) {
    if(!query || !['mark','target'].includes(query.mode))throw Error('无效的移动观察');
    const current=await capture();
    if(query.mode==='target' && (query.session!==session || query.document_id!==current.document_id))return {changed_document:true};
    let result,failure;
    try {
      const doc=ps.app.activeDocument;
      if(doc.id!==current.document_id){
        if(query.mode==='target')return {changed_document:true};
        throw Error('读取期间文档已改变');
      }
      const tree=await snapshot(doc,{minimum:1,moveInfo:true});
      result=plan(doc,tree,query.mode==='mark'?current.layer_ids:query.source_ids,current).info;
    } catch(error) {failure=error;}
    const latest=await capture();
    if(!matches(current,latest)){
      if(query.mode==='target')return latest.document_id===current.document_id && latest.session===current.session?
        {changed_selection:true}:{changed_document:true};
      throw Error('读取期间选区已改变');
    }
    if(failure)throw failure;
    return result;
  }

  async function execute(request) {
    const p=request.move;
    if(!p || Object.keys(p).sort().join(',')!=='placement,source_ids,target_ids' || !valid(p.source_ids) ||
        !valid(p.target_ids) || !['before','after'].includes(p.placement) || !same(p.target_ids,request.target?.layer_ids))
      throw Error('无效的移动参数');
    let uncertain=false;
    try{return await ps.core.executeAsModal(async context=>{
      const check=()=>{if(context.isCancelled || !Number.isFinite(request.expires_at_ms) || Date.now()>request.expires_at_ms)throw Error('移动已取消或超时');};
      check();
      const current=await capture();
      if(!matches(current,request.target))throw Error('移动目标已改变');
      const doc=ps.app.activeDocument;
      if(doc.id!==current.document_id)throw Error('移动目标已改变');
      // Inside the modal transaction the batched descriptors contain current
      // locks, topology and clipping flags. Older hosts use a complete DOM tree.
      const before=await snapshot(doc,{clipping:true,moveInfo:true});
      if(request.consumeMove)request.consumeMove();
      const {roots,parent,top,bottom,resolve,info}=plan(doc,before,p.source_ids,current);
      const above=p.placement==='before',reason=above?info.reason_before:info.reason_after;
      if(reason)throw Error(reason);
      const anchor=above?top:bottom,moving=new Set(roots.map(e=>e.id)),expected=new Map();
      for(const [id,siblings] of before.children)expected.set(id,siblings.filter(n=>!moving.has(n)));
      const destination=expected.get(parent),anchorIndex=destination.indexOf(anchor.id);
      // Photoshop 24.0.1 can place a group outside the destination when the
      // anchor is its last child. Enter above that anchor, verify the actual
      // parent, then place below it from inside the same group.
      const entering=!above && parent!==null && anchorIndex===destination.length-1?
        roots.filter(entry=>before.children.has(entry.id) && entry.parent!==parent):[];
      let staged;
      if(entering.length){
        const groupIds=new Set(entering.map(entry=>entry.id));
        staged=new Map([...before.children].map(([id,siblings])=>[id,siblings.filter(n=>!groupIds.has(n))]));
        const siblings=staged.get(parent);
        siblings.splice(siblings.indexOf(anchor.id),0,...groupIds);
      }
      destination.splice(anchorIndex+(above?0:1),0,...moving);
      // A clipped layer keeps the same base even when sources cross parent groups.
      const clipping=(tree,order)=>{
        const bases=new Map();
        for(const siblings of order.values()){
          let base=null;
          for(let i=siblings.length-1;i>=0;--i){
            const id=siblings[i],clipped=tree.byId.get(id).clipped;
            if(typeof clipped!=='boolean')throw Error('无法核验图层的剪贴关系');
            if(clipped)bases.set(id,base);else base=id;
          }
        }
        return bases;
      };
      const links=clipping(before,before.children);
      const preservesClipping=(tree,order)=>{
        const now=clipping(tree,order);
        return now.size===links.size && [...links].every(([id,base])=>now.has(id) && now.get(id)===base);
      };
      if(!preservesClipping(before,expected) || staged && !preservesClipping(before,staged))
        throw Error('移动会改变剪贴关系，请一并标记剪贴层和底层');
      // Resolve the actual move references before the first move changes any index.
      // Ancestors need only an exact ID and the indexed child collection.
      const bind=entry=>{
        const layer=resolve(entry);
        if(before.native && (layer.kind===ps.constants.LayerKind.GROUP)!==before.children.has(entry.id))
          throw Error('移动前图层树已改变');
        return layer;
      };
      const anchorLayer=bind(anchor),movingLayers=(above?roots:[...roots].reverse()).map(bind),enteringLayers=entering.map(bind);
      const equalTree=(tree,order)=>tree.children.size===order.size && [...order].every(([id,ids])=>same(tree.children.get(id),ids));
      async function verifyPlacement(order, label){
        check();
        if(ps.app.activeDocument.id!==doc.id)throw Error(label+'文档已改变');
        let afterTree=await snapshot(doc,{clipping:true,preferNative:before.native===true});
        // Confirm any unexpected native readback independently before rolling
        // back. The DOM snapshot verifies both order and clipping in the same
        // modal scope without repeating the move.
        if(afterTree.native && (!equalTree(afterTree,order) || !preservesClipping(afterTree,order)))
          afterTree=domSnapshot(doc,true);
        if(!equalTree(afterTree,order)){
          for(const [parent,siblings] of order){
            const actual=afterTree.children.get(parent)??[];
            let index=0;
            while(index<Math.min(siblings.length,actual.length) && siblings[index]===actual[index])index++;
            if(index<Math.max(siblings.length,actual.length))
              throw Error(label+'父组或层序读回不符：父组 '+(parent??'文档根')+'，第 '+(index+1)+' 层预期 '+(siblings[index]??'无')+'，实际 '+(actual[index]??'无'));
          }
          throw Error(label+'父组数量读回不符');
        }
        if(!preservesClipping(afterTree,order))throw Error(label+'剪贴关系读回不符');
        check();
      }
      if(!matches(current,await capture()))throw Error('移动前选区已改变');
      check();
      if(equalTree(before,expected))return {verified:true,unchanged:true,count:roots.length};
      const history=await context.hostControl.suspendHistory({documentID:doc.id,name:'剪切移动图层'});
      uncertain=true;
      try {
        for(const layer of enteringLayers){
          check();
          await layer.move(anchorLayer,ps.constants.ElementPlacement.PLACEBEFORE);
        }
        if(staged)await verifyPlacement(staged,'入组时的');
        for(const layer of movingLayers){
          check();
          await layer.move(anchorLayer,above?ps.constants.ElementPlacement.PLACEBEFORE:ps.constants.ElementPlacement.PLACEAFTER);
        }
        await verifyPlacement(expected,'移动后的');
        const descriptors=roots.map((entry,i)=>({_obj:'select',_target:[{_ref:'layer',_id:entry.id},{_ref:'document',_id:doc.id}],
          ...(i?{selectionModifier:{_enum:'selectionModifierType',_value:'addToSelection'}}:{}),makeVisible:false,_options:{dialogOptions:'dontDisplay'}}));
        const selected=await ps.action.batchPlay(descriptors,{}),after=await capture();
        if(selected.length!==descriptors.length || selected.some(r=>r._obj==='error') ||
            after.document_id!==doc.id || !same(after.layer_ids,[...moving].sort((a,b)=>a-b)))throw Error('移动后的选区读回不符');
        check();
      } catch(error) {
        try{
          await context.hostControl.resumeHistory(history,false);
          const restored=await snapshot(doc,{clipping:true,preferNative:before.native===true});
          if(!matches(current,await capture()) || !equalTree(restored,before.children) || !preservesClipping(restored,before.children))throw Error('回滚读回不符');
          uncertain=false;
        }catch(_){error.resultUnknown=true;}
        throw error;
      }
      try{await context.hostControl.resumeHistory(history,true);}catch(error){error.resultUnknown=true;throw error;}
      return {verified:true,count:roots.length};
    },{commandName:'剪切移动图层',timeOut:0});}catch(error){
      if(uncertain){const unknown=Error('移动或回滚结果待核对');unknown.resultUnknown=true;throw unknown;}
      throw error;
    }
  }
  return {inspect,execute};
}

// Fixed reference-Caps actions. No menu letters, synthetic keys or IME changes.
function createCapsActions(ps,session,capture,selectionContext,readNativeTree,captureSelection,nativeSelection=false,clipboardLayerWritable) {
  let styleClipboard=false;
  // The native strategy prepares fresh feedback after modal exit; its DOM copy is discarded.
  const readFeedback=()=>nativeSelection?null:selectionContext();
  const commands=['moveDocumentTop','moveDocumentBottom','selectAbove','selectBelow','extendAbove','extendBelow','moveUp','moveDown','copyStyle','pasteStyle','editStyle','convertSmartObject','convertSmartObjectsIndividually','renameLayer','collapseGroups'];
  // One return point per UXP session. Never retain a DOM object, document or image.
  let folded=null,groupHint=null;
  const sameIds=(a,b)=>a.length===b.length && a.every((id,i)=>id===b[i]);
  const sameSelection=(a,b)=>a.document_id===b.document_id && a.active_layer_id===b.active_layer_id &&
    sameIds(a.layer_ids,b.layer_ids);
  function groupEvent(event,descriptor){
    if(['open','close','delete','undo','redo'].includes(event))groupHint=null;
    if(!folded)return;
    const ref=descriptor?._target?.[0];
    if(event==='open'||event==='close'||event==='delete'||event==='undo'||event==='redo'||
      (event==='select' && (ref?._ref==='document' ||
        (ref?._ref==='layer' && ref._id>0 && !folded.groups.layer_ids.includes(ref._id)))))folded=null;
  }
  function observeGroups(selection,verifyCurrent){
    // This hint only determines which properties to ask PS for. Both the
    // selection and every parent are read again before using any state.
    const ids=selection?.layer_ids,groups=selection?.collapse_group_ids;
    if(selection?.session===session && Array.isArray(ids) && ids.length>0 && ids.length<=4 &&
       Array.isArray(groups) && groups.length>0 && groups.length<=ids.length &&
       groups.every(id=>Number.isSafeInteger(id) && id>0))
      groupHint={document:selection.document_id,ids:ids.slice(),groups:groups.slice()};
    if(!folded)return;
    // An interrupted background snapshot can coincide with a selection
    // change. Confirm just the IDs, without waiting for the next full read.
    if(!selection && verifyCurrent){
      try {if(verifyCurrent(folded.groups))return;} catch(_){}
    }
    if(!selection || folded.groups.document_id!==selection.document_id ||
        !sameIds(folded.groups.layer_ids,selection.layer_ids))folded=null;
  }
  async function collapseGroups(context,request,started) {
    const entered=Date.now();
    let hostCalls=0,descriptors=0;
    const target=request.target,property='layerSectionExpanded';
    const shortcut=request.capture_current===true && request.capture_session===session;
    const saved=shortcut && folded && sameSelection(folded.groups,target)?folded:null;
    folded=null;
    const docRef={_ref:'document',_id:target.document_id};
    const identity=[nativeSelectionProperty('documentID'),nativeSelectionProperty('targetLayersIDs'),
      nativeSelectionProperty('layerID',true)];
    const member=(id,position,state=false)=>({_obj:'multiGet',_target:{_ref:[{_ref:'layer',_id:id},docRef]},
      extendedReference:[['layerID','parentLayerID','layerSection',...(position?['itemIndex']:[]),...(state?[property]:[])]],
      options:{failOnMissingProperty:false,failOnMissingElement:false},_options:{dialogOptions:'silent'}});
    const reference=id=>[{_ref:'property',_property:property},{_ref:'layer',_id:id},docRef];
    // Within this modal only, keep short ID-only batches together. Larger
    // selections and the panel use the host's asynchronous scheduling.
    const small=shortcut && target.layer_ids.length<=4 && (!saved || saved.source.layer_ids.length<=4);
    const play=(commands,options={})=>{
      hostCalls++;descriptors+=commands.length;
      return ps.action.batchPlay(commands,small && commands.length<=12?{...options,synchronousExecution:true}:options);
    };
    // Only the selected IDs and their groups are queried. Each read checks
    // selection and active layer in the same host call as the requested data.
    const groupState=id=>({_obj:'get',_target:reference(id),_options:{dialogOptions:'silent'}});
    async function read(expected,groups=[],ids=[],positionFrom=Infinity,actions=[],hints=[],combine=true){
      // Speculative properties come last. A vanished group can never replace
      // the document, active layer or membership checks at the head.
      // On return from a shortcut the selected groups also appear at the
      // front of the membership read. Ask for expansion in the same multiGet.
      // Never combine a verification after writes or omit an identity check.
      const merge=combine && small && saved && !actions.length && groups.length && groups.every((id,i)=>ids[i]===id);
      const separate=merge?[]:groups;
      const result=await play([...actions,...identity,...separate.map(groupState),
        ...ids.map((id,i)=>member(id,i>=positionFrom,merge && i<groups.length)),...hints.map(id=>hints.length===1?groupState(id):{
          ...member(id,false),extendedReference:[['layerID',property,'itemIndex']]})],
        actions.length?{immediateRedraw:false}:{});
      // Only a returned rejection permits rollback. A thrown batch or a
      // missing write receipt remains unknown and is never submitted again.
      if(actions.length){
        const replies=result?.slice(0,actions.length);
        if(replies?.some(row=>row?._obj==='error'))await rollback();
        if(!accepted(replies,actions.length))throw Error('无法确认图层组操作结果');
      }
      const rows=actions.length?result.slice(actions.length):result;
      const refs=rows?.[1]?.targetLayersIDs;
      if(rows?.[0]?.documentID!==expected.document_id || rows[2]?.layerID!==expected.active_layer_id ||
        !Array.isArray(refs)||refs.some(r=>r?._ref!=='layer')||
        !sameIds(expected.layer_ids,refs.map(r=>r._id).sort((a,b)=>a-b)))throw Error('折叠目标已改变');
      const states=groups.map((id,i)=>rows[i+3]?.[property]);
      if(merge && groups.some((id,i)=>rows[3+i]?.layerID!==id || !rows[3+i]?.layerSection ||
        !Number.isSafeInteger(rows[3+i]?.parentLayerID) || typeof states[i]!=='boolean')){
        // A host lacking one of these fields can still do the original
        // read-only check. No operation has run and no actions are replayed.
        return read(expected,groups,ids,positionFrom,[],hints,false);
      }
      if(states.some(v=>typeof v!=='boolean'))throw Error('无法核对图层组展开状态');
      const members=ids.map((id,i)=>{
        const row=rows[3+separate.length+i],section=row?.layerSection?._value;
        if(row?.layerID!==id || !Number.isSafeInteger(row.parentLayerID) ||
          !['layerSectionStart','layerSectionContent'].includes(section))return null;
        return {parent:Math.max(0,row.parentLayerID),group:section==='layerSectionStart',
          ...(i>=positionFrom?{index:row.itemIndex}:{})};
      });
      const hinted=hints.map((id,i)=>{
        const row=rows[3+separate.length+ids.length+i];
        if(row?._obj==='error' || hints.length>1 && row?.layerID!==id)return null;
        return {expanded:row?.[property],index:row?.itemIndex};
      });
      return {states,members,hinted};
    }
    const sameMembers=(a,b)=>a.length===b.length && a.every((v,i)=>v && v.parent===b[i].parent && v.group===b[i].group);
    // For an exact return to the folded selection the group IDs are known.
    // Fetch their state and the original layers' current parents together.
    const compact=saved && saved.source.layer_ids.length>1 && saved.source.layer_ids.length<=16;
    const hints=small && !saved && groupHint?.document===target.document_id &&
      sameIds(groupHint.ids,target.layer_ids)?groupHint.groups:[];
    const initial=saved?await read(target,target.layer_ids,target.layer_ids.concat(saved.source.layer_ids),
      compact?target.layer_ids.length:Infinity):
      await read(target,[],target.layer_ids,Infinity,[],hints);
    const members=saved?initial.members.slice(0,target.layer_ids.length):initial.members;
    if(members.some(v=>!v))throw Error('无法核对图层所属组');
    const owners=members.map((v,i)=>v.group?target.layer_ids[i]:v.parent);
    const groups=[...new Set(owners.filter(Boolean))].sort((a,b)=>a-b);
    if(!groups.length)throw Error('请选择图层组或组内的图层');
    if(!shortcut && (!Array.isArray(target.collapse_group_ids)||!sameIds(groups,target.collapse_group_ids)))
      throw Error('图层所在组已改变，请重新打开菜单');
    const primary=owners[target.layer_ids.indexOf(target.active_layer_id)] || groups[0];
    const groupTarget={session,document_id:target.document_id,active_layer_id:primary,layer_ids:groups};
    const foldingLayers=shortcut && !sameSelection(target,groupTarget);
    if(saved && foldingLayers)throw Error('图层所在组已改变');
    const hinted=sameIds(hints,groups) && initial.hinted.every(v=>typeof v?.expanded==='boolean');
    const before=saved?initial.states:hinted?initial.hinted.map(v=>v.expanded):(await read(target,groups)).states;
    const expanded=shortcut && !foldingLayers && before.every(v=>!v);
    const original=saved?.source;
    const live=original?initial.members.slice(target.layer_ids.length):[];
    const restore=expanded && !!original && sameMembers(live,saved.members);
    const desired=restore?original:foldingLayers?groupTarget:target;
    const changeSelection=foldingLayers || restore;
    const set=(ids,to)=>ids.map(id=>({_obj:'set',_target:reference(id),to,
      _options:{dialogOptions:'dontDisplay'}}));
    const select=expected=>{
      const active=expected.active_layer_id;
      const ordered=expected.layer_ids.filter(id=>id!==active).concat(active);
      return ordered.map((id,i)=>({_obj:'select',
        _target:[{_ref:'layer',_id:id},{_ref:'document',_id:target.document_id}],makeVisible:false,
        ...(i?{selectionModifier:{_enum:'selectionModifierType',_value:'addToSelection'}}:{}),
        _options:{dialogOptions:'dontDisplay'}}));
    };
    const accepted=(rows,n)=>Array.isArray(rows)&&rows.length===n&&rows.every(r=>r&&r._obj!=='error');
    function orderedSelection(expected,positions){
      // A multi-reference select activates the topmost layer regardless of
      // reference order. Only use it when this also preserves the primary.
      if(positions && expected.layer_ids.length>1 && positions.length===expected.layer_ids.length){
        const active=expected.layer_ids.indexOf(expected.active_layer_id),top=positions[active].index;
        if(positions.every((m,i)=>Number.isSafeInteger(m.index) && (i===active || m.index<top))){
          const refs=expected.layer_ids.map(id=>({_ref:'layer',_id:id}));
          return [{_obj:'select',_target:[...refs,docRef],makeVisible:false,
            _options:{dialogOptions:'dontDisplay'}}];
        }
      }
      return select(expected);
    }
    const expired=()=>context.isCancelled || Date.now()>request.expires_at_ms;
    if(expired())throw Error('Cancelled or expired');
    const checkedAt=Date.now();
    let written=false,restored=false;
    async function rollback(){
      const current=await capture();
      if(context.isCancelled||current.document_id!==target.document_id)throw Error('无法确认图层组恢复目标');
      if(!sameSelection(current,target)){
        // A rejected first select can leave the original selection in place
        // while Photoshop still applies a later addToSelection in this batch.
        const allowed=new Set([...target.layer_ids,...desired.layer_ids]);
        if(!changeSelection || !current.layer_ids.length || !current.layer_ids.every(id=>allowed.has(id)))
          throw Error('图层选择已改变，无法确认恢复');
        const prior=await read(current,[],target.layer_ids);
        if(!sameMembers(prior.members,members) || context.isCancelled ||
          !accepted(await play(select(target),{immediateRedraw:false}),target.layer_ids.length))throw Error('无法恢复原选择');
      }
      const now=await read(target,groups,target.layer_ids);
      if(!sameMembers(now.members,members))throw Error('无法核对原图层组');
      for(const state of [true,false]){
        const ids=groups.filter((id,i)=>before[i]===state && now.states[i]!==state);
        if(!ids.length)continue;
        if(context.isCancelled||!accepted(await play(set(ids,state),{immediateRedraw:false}),ids.length))throw Error('无法确认图层组恢复状态');
      }
      const after=await read(target,groups,target.layer_ids);
      restored=sameMembers(after.members,members) && sameIds(after.states,before);
      throw Error(restored?'操作失败，已核对原展开状态和选择':'无法确认图层组恢复状态');
    }
    try {
      let states=before,actions=[];
      if(foldingLayers){
        actions=orderedSelection(desired,hinted && before.every(Boolean)?initial.hinted:null);
        // Selecting a nested group can expand a previously closed ancestor.
        // Re-read mixed states before deciding which groups to change.
        if(!small || !before.every(Boolean)){
          written=true;
          states=(await read(desired,groups,[],Infinity,actions)).states;
          actions=[];
        }
      }
      const changes=groups.filter((id,i)=>states[i]!==expanded);
      if(expired()){
        if(written)await rollback();
        throw Error('Cancelled or expired');
      }
      actions.push(...set(changes,expanded));
      if(actions.length && (!restore || !small)){
        written=true;
        const after=await read(foldingLayers?desired:target,groups,[],Infinity,actions);
        if(after.states.some(v=>v!==expanded))await rollback();
        actions=[];
      }
      if(restore){
        if(expired()){
          if(written)await rollback();
          throw Error('Cancelled or expired');
        }
        written=true;
        const after=await read(original,groups,original.layer_ids,Infinity,
          actions.concat(orderedSelection(original,compact?live:null)));
        if(after.states.some(v=>!v)||!sameMembers(after.members,saved.members))await rollback();
      }
      if(small && (restore || foldingLayers))
        groupHint={document:target.document_id,ids:(restore?original:target).layer_ids.slice(),groups:groups.slice()};
      if(foldingLayers)folded={groups:groupTarget,members,source:{document_id:target.document_id,
        active_layer_id:target.active_layer_id,layer_ids:target.layer_ids.slice()}};
      return {verified:true,count:changes.length,group_ids:groups,expanded,selected_groups:shortcut && !restore,
        restored_layers:restore?original.layer_ids.length:0,command:request.command,
        group_timings_ms:{modal_wait_ms:entered-started,precheck_ms:checkedAt-entered,
          apply_verify_ms:Date.now()-checkedAt,host_calls:hostCalls,descriptors},
        selection_context:shortcut?null:readFeedback()};
    } catch(error) {
      if(written&&!restored)error.resultUnknown=true;
      throw error;
    }
  }
  async function readOrder(doc,minimum=32,includeParents=false) {
    // Photoshop's AM count includes nested layers and section markers.
    try {
      const native=await readNativeTree(doc,{minimum});
      if(native)return includeParents?native.rows.map(row=>[row.layerID,row.parentLayerID>0?row.parentLayerID:null]):native.order;
    }catch(_){}
    const order=[];
    function walk(layers,parent){for(const layer of layers){
      const id=layer.id;order.push(includeParents?[id,parent]:id);
      if(layer.kind===ps.constants.LayerKind.GROUP)walk(layer.layers,id);
    }}
    walk(doc.layers,null);return order;
  }
  async function pasteStyles(request) {
    const target=request.target,ids=target?.layer_ids;
    const knownStyle=request.known_style_paste===true;
    const startedAt=Date.now(),timings={};
    let attempted=false,lockRefused=false;
    if(target?.session!==session || !Number.isSafeInteger(target.document_id) || target.document_id<=0 ||
        !Array.isArray(ids) || !ids.includes(target.active_layer_id) ||
        ids.some((id,index)=>!Number.isSafeInteger(id) || id<1 || index>0 && ids[index-1]>=id))throw Error('Caps target changed');
    const sameTarget=value=>value.session===session && value.document_id===target.document_id &&
      value.active_layer_id===target.active_layer_id && value.layer_ids.join(',')===ids.join(',');
    const layerFields=['layerID','layerEffects','itemIndex','parentLayerID','layerLocking','background','visible','layerSection'];
    const docID=target.document_id;
    const documentProperty=name=>({_obj:'get',_target:[{_ref:'property',_property:name},{_ref:'document',_id:docID}],
      _options:{dialogOptions:'dontDisplay'}});
    const activeProperty={_obj:'get',_target:[{_ref:'property',_property:'layerID'},
      {_ref:'layer',_enum:'ordinal',_value:'targetEnum'}],_options:{dialogOptions:'dontDisplay'}};
    const descriptors=[documentLayerCount(docID),
      ...ids.map(id=>({_obj:'multiGet',_target:{_ref:[{_ref:'layer',_id:id},{_ref:'document',_id:docID}]},
        extendedReference:[layerFields],options:{failOnMissingProperty:false,failOnMissingElement:true},
        _options:{dialogOptions:'dontDisplay'}})),documentProperty('targetLayersIDs'),activeProperty];
    const checkDocument=()=>{if(ps.app.activeDocument.id!==docID)throw Error('Caps target changed');};
    function checkUnlocked(locked) {
      if(!locked)return;
      lockRefused=true;
      throw Error('请先解锁目标图层或父组');
    }
    function selectedLayers(doc) {
      const selected=new Map(Array.from(doc.activeLayers,layer=>[layer.id,layer]));
      if(selected.size!==ids.length || ids.some(id=>!selected.has(id)))throw Error('Caps target changed');
      return selected;
    }
    function ancestorState(parentIDs,selected,clipboardProof) {
      if(parentIDs.every(id=>id<=0))return [];
      return ids.map((id,index)=>{
        if(parentIDs[index]<=0)return [];
        let parent=selected.get(id).parent;
        if(parent?.id!==parentIDs[index])throw Error('Caps target parent changed');
        const chain=[],seen=new Set();
        while(parent && parent.kind===ps.constants.LayerKind.GROUP){
          if(!Number.isSafeInteger(parent.id) || seen.has(parent.id) || seen.size>=64)throw Error('Invalid layer ancestry');
          checkUnlocked(clipboardProof?!clipboardLayerWritable(parent,false):parent.allLocked);
          seen.add(parent.id);chain.push([parent.id,parent.visible]);parent=parent.parent;
        }
        if(!chain.length || parent && parent.id!==docID)throw Error('Caps target parent changed');
        return chain;
      });
    }
    async function nativeSnapshot(doc,clipboardProof,values) {
      if(values===undefined)try{values=await ps.action.batchPlay(descriptors,{});}catch(_){return null;}
      checkDocument();
      if(!Array.isArray(values) || values.length!==descriptors.length)return null;
      const [chosen,active]=values.slice(-2),refs=chosen?.targetLayersIDs;
      if(!Array.isArray(refs) || refs.some(ref=>ref?._ref!=='layer' || !Number.isSafeInteger(ref._id) || ref._id<=0) ||
          !Number.isSafeInteger(active?.layerID))return null;
      const actual=refs.map(ref=>ref._id).sort((a,b)=>a-b);
      if(actual.join(',')!==ids.join(',') || active.layerID!==target.active_layer_id)throw Error('Caps target changed');
      const total=values[0]?.numberOfLayers,rows=values.slice(1,-2);
      if(!Number.isSafeInteger(total) || total<ids.length || rows.some(row=>
          !Number.isSafeInteger(row?.layerID) || row._obj==='error' || !Number.isSafeInteger(row.itemIndex) || row.itemIndex<1 ||
          row.itemIndex>total+1 || !Number.isSafeInteger(row.parentLayerID) ||
          row.layerEffects!==undefined && (!row.layerEffects || typeof row.layerEffects!=='object' || Array.isArray(row.layerEffects))))return null;
      if(rows.some((row,index)=>row.layerID!==ids[index]))throw Error('Caps target changed');
      const parents=rows.map(row=>row.parentLayerID);
      const missingDOM=row=>typeof row.background!=='boolean' || typeof row.visible!=='boolean' ||
        typeof row.layerLocking?.protectAll!=='boolean' || typeof row.layerLocking?.protectPosition!=='boolean';
      const selected=clipboardProof || parents.some(id=>id>0) || rows.some(row=>missingDOM(row) || !row.layerSection)?selectedLayers(doc):null;
      const position=rows.map(row=>{
        const layer=selected?.get(row.layerID);
        const known=(native,key)=>typeof native==='boolean'?native:layer?.[key];
        const locks=[known(row.background,'isBackgroundLayer'),known(row.layerLocking?.protectAll,'allLocked'),
          known(row.layerLocking?.protectPosition,'positionLocked')];
        const visible=known(row.visible,'visible');
        if(locks.some(value=>typeof value!=='boolean') || typeof visible!=='boolean')throw Error('图层锁定或可见性读回不完整');
        checkUnlocked(locks.some(Boolean) || clipboardProof && !clipboardLayerWritable(layer,true));
        const section=row.layerSection?._value;
        if(section!==undefined && !['layerSectionStart','layerSectionContent'].includes(section) ||
           section===undefined && layer?.kind==null)throw Error('无法核对图层组类型');
        const group=section===undefined?layer.kind===ps.constants.LayerKind.GROUP:section==='layerSectionStart';
        return [row.layerID,row.itemIndex,row.parentLayerID,visible,group];
      });
      const ancestors=ancestorState(parents,selected,clipboardProof);
      checkDocument();
      return {scope:'native',hasGroup:position.some(row=>row[4]),effects:rows.map(row=>row.layerEffects??null),
        structure:[total,position,ancestors]};
    }
    async function legacySnapshot(doc,clipboardProof) {
      if(!sameTarget(await capture()))throw Error('Caps target changed');
      const selected=selectedLayers(doc);
      const parents=ids.map(id=>{
        const layer=selected.get(id);
        checkUnlocked(clipboardProof?!clipboardLayerWritable(layer,true):layer.isBackgroundLayer || layer.allLocked || layer.positionLocked);
        const parent=layer.parent;
        return parent?.kind===ps.constants.LayerKind.GROUP?parent.id:null;
      });
      const ancestors=ancestorState(parents,selected,clipboardProof);
      const rows=await readLayerEffects(ps,doc,ids);
      const tree=[];
      function walk(layers,parent){
        for(const layer of layers){
          tree.push([layer.id,parent,layer.visible]);
          if(layer.kind===ps.constants.LayerKind.GROUP)walk(layer.layers,layer.id);
        }
      }
      walk(doc.layers,null);
      if(ids.some(id=>!tree.some(row=>row[0]===id)) || !sameTarget(await capture()))throw Error('Caps target changed');
      return {scope:'legacy',hasGroup:ids.some(id=>selected.get(id).kind===ps.constants.LayerKind.GROUP),
        effects:rows.map(row=>row.layerEffects??null),structure:[tree,ancestors]};
    }
    async function snapshot(doc,scope,clipboardProof=false,values){
      checkDocument();
      let state=scope==='legacy'?null:await nativeSnapshot(doc,clipboardProof,values);
      if(!state && scope==='native')throw Error('粘贴样式图层状态读回不完整');
      if(!state)state=await legacySnapshot(doc,clipboardProof);
      if(!state.hasGroup)return state;
      // An older host can silently ignore a group-paste option. Even when a
      // group already had effects, never accept a write to an unselected child.
      const tree=state.scope==='legacy'?state.structure[0]:await readOrder(doc,1,true);
      const selected=new Set(ids),inside=new Set(),children=[];
      for(const [id,parent] of tree){
        if(selected.has(id))inside.add(id);
        else if(inside.has(parent)){
          inside.add(id);
          children.push(id);
        }
      }
      if(ids.some(id=>!inside.has(id)))throw Error('Caps target changed');
      state.children=[];
      for(let i=0;i<children.length;i+=32){
        const rows=await readLayerEffects(ps,doc,children.slice(i,i+32));
        for(const row of rows)state.children.push([row.layerID,row.layerEffects??null]);
      }
      checkDocument();
      if(!sameTarget(await captureSelection()))throw Error('Caps target changed');
      return state;
    }
    async function play(commands) {
      const results=await ps.action.batchPlay(commands,{});
      if(!Array.isArray(results))throw Error('图层样式粘贴回执不完整');
      for(const result of results)if(!result || result._obj==='error'){
        const error=Error(result?.message || 'Photoshop rejected command');error.cancelled=result?.result===-128;throw error;
      }
      if(results.length!==commands.length)throw Error('图层样式粘贴回执不完整');
      return results;
    }
    let uncertain=false,committed=false;
    try{return await ps.core.executeAsModal(async context=>{
      let at=Date.now();timings.modal_wait_ms=at-startedAt;
      const check=()=>{if(context.isCancelled || Date.now()>request.expires_at_ms)throw Error('Cancelled or expired');};
      check();checkDocument();
      if(!knownStyle){
        // A direct command already carries a target. Reject a changed
        // selection before Photoshop reserves any history for it.
        if(!sameTarget(await captureSelection()))throw Error('Caps target changed');
        check();checkDocument();at=Date.now();
      }
      const doc=ps.app.activeDocument;
      const history=await context.hostControl.suspendHistory({documentID:docID,name:'Menu pasteStyle'});
      timings.history_open_ms=Date.now()-at;at=Date.now();
      let before;
      try {
        // Snapshot after reserving history. The active selection in this
        // batch is the final check before Photoshop's selection-based paste.
        try {before=await snapshot(doc,null,knownStyle);}
        finally {timings.before_snapshot_ms=Date.now()-at;at=Date.now();}
        // Without this flag Photoshop applies effects to the group's contents.
        // Use the current Photoshop style clipboard, including native copies.
        check();checkDocument();attempted=true;
        // Only batch reads already proven to work by this modal's preflight.
        // Keep the write first and unique, even if a following get fails.
        const combined=knownStyle && before.scope==='native' && !before.hasGroup;
        const paste={_obj:'pasteEffects',...(before.hasGroup?{allowPasteFXOnLayerSet:true}:{}),
          _options:{dialogOptions:'dontDisplay'}};
        const replies=await play(combined?[paste,...descriptors]:[paste]);
        timings[combined?'write_and_read_ms':'write_ms']=Date.now()-at;at=Date.now();
        const after=await snapshot(doc,before.scope,false,combined?replies.slice(1):undefined);
        if(after.effects.some(value=>!value) || !sameDescriptor(after.children,before.children) ||
           after.hasGroup!==before.hasGroup || !sameDescriptor(after.structure,before.structure))
          throw Error('粘贴样式未通过读回核验');
        timings.after_snapshot_ms=Date.now()-at;at=Date.now();
        // The smart clipboard refreshes the menu cooperatively after its
        // receipt. Don't enumerate siblings in the modal for that same UI.
        const feedback=knownStyle?null:readFeedback();
        timings.feedback_ms=Date.now()-at;at=Date.now();
        check();uncertain=true;await context.hostControl.resumeHistory(history,true);committed=true;uncertain=false;
        timings.history_commit_ms=Date.now()-at;
        return {verified:true,count:ids.length,command:request.command,selection_context:feedback,
          style_snapshot_scope:before.scope,style_timings_ms:timings};
      }catch(error){
        if(!uncertain)try {
          await context.hostControl.resumeHistory(history,false);
          if(attempted && !sameDescriptor(await snapshot(doc,before.scope),before))throw Error('样式回滚读回不符');
        }catch(_){uncertain=true;}
        uncertain=uncertain || !!error.resultUnknown;
        if(knownStyle && !attempted && lockRefused && !uncertain)
          return {verified:true,count:0,not_executed:true,style_timings_ms:timings};
        if(error.cancelled && !uncertain)return {verified:true,cancelled:true,count:0,command:request.command,selection_context:readFeedback()};
        throw error;
      }
    },{commandName:'Menu pasteStyle',timeOut:0});}
    catch(error){
      if(!uncertain && !committed && (!knownStyle || attempted))throw error;
      const wrapped=Error(error?.message??String(error));
      if(uncertain || committed)wrapped.resultUnknown=true;
      else wrapped.notExecuted=true;
      throw wrapped;
    }
  }
  async function styles(request,source) {
    const {command,target}=request;
    if(command==='pasteStyle')return pasteStyles(request);
    const cachedSelection=source?.cachedSelection===true;
    const timings=cachedSelection?{route:'cached-style',options_ms:source.optionsMs}:null;
    const modalStarted=timings?Date.now():0;
    let uncertain=false;
    try{return await ps.core.executeAsModal(async context=>{
      if(timings)timings.modal_wait_ms=Date.now()-modalStarted;
      const check=()=>{if(context.isCancelled || Date.now()>request.expires_at_ms)throw Error('Cancelled or expired');};
      const sameTarget=value=>value.session===session && value.document_id===target.document_id &&
        value.active_layer_id===target.active_layer_id && value.layer_ids.join(',')===target.layer_ids?.join(',');
      const ids=target.layer_ids;
      let effects=source?.effects;
      check();
      if(cachedSelection){
        if(ids?.length!==1 || ids[0]!==target.active_layer_id)throw Error('此操作需要单选图层');
      }else{
        if(!sameTarget(await capture()))throw Error('Caps target changed');
        const doc=ps.app.activeDocument,selected=Array.from(doc.activeLayers);
        if(doc.id!==target.document_id || selected.length!==ids.length || !ids.includes(target.active_layer_id) ||
            selected.some(l=>!ids.includes(l.id)))throw Error('Caps target missing');
        if(ids.length!==1)throw Error('此操作需要单选图层');
        if(!source)effects=(await readLayerEffects(ps,doc,ids))[0].layerEffects;
      }
      if(!effects)throw Error('当前图层没有可复制的样式');
      if(!cachedSelection && !sameTarget(await capture()))throw Error('Caps target changed');
      try {
        check();
        const before=timings?Date.now():0;
        // This guard reads the exact single selection and its history inside
        // the modal; capture() would repeat the same document and layer reads.
        if(source)source.check();
        const copiedAt=timings?Date.now():0;
        if(timings)timings.precheck_ms=copiedAt-before;
        const [result]=await ps.action.batchPlay([{_obj:'copyEffects',_options:{dialogOptions:'dontDisplay'}}],{});
        const after=timings?Date.now():0;
        if(timings)timings.native_copy_ms=after-copiedAt;
        if(!result || result._obj==='error'){
          const error=Error(result?.message || 'Photoshop rejected command');error.cancelled=result?.result===-128;throw error;
        }
        if(cachedSelection)check();
        else if(!sameTarget(await capture()))throw Error('Caps selection changed');
        if(source)source.check();
        if(timings)timings.postcheck_ms=Date.now()-after;
        const feedback=source?null:readFeedback();
        styleClipboard=true;
        return {verified:true,count:ids.length,command,selection_context:feedback,...(timings?{copy_timing:timings}:{})};
      }catch(error){
        uncertain=!!error.resultUnknown;
        if(error.cancelled && !uncertain)return {verified:true,cancelled:true,count:0,command,selection_context:readFeedback()};
        throw error;
      }
    },{commandName:'Menu '+command,timeOut:0});}
    catch(error){
      if(!uncertain)throw error;
      const wrapped=Error(error?.message??String(error));wrapped.resultUnknown=true;throw wrapped;
    }
  }
  async function convertIndividually(request) {
    return ps.core.executeAsModal(async context=>{
      const check=()=>{if(context.isCancelled || Date.now()>request.expires_at_ms)throw Error('Cancelled or expired');};
      check();const actual=await capture(),expected=request.target;
      const sameTarget=value=>value.document_id===actual.document_id && value.active_layer_id===actual.active_layer_id && value.layer_ids.join(',')===actual.layer_ids.join(',');
      if(expected?.session!==session || !sameTarget(expected))throw Error('Smart object target changed');
      const doc=ps.app.activeDocument,k=ps.constants.LayerKind;
      function tree(layers,parent=null){return Array.from(layers).flatMap(l=>[{layer:l,id:l.id,parent},...(l.kind===k.GROUP?tree(l.layers,l.id):[])]);}
      const before=tree(doc.layers),selected=before.filter(l=>actual.layer_ids.includes(l.id)),byId=new Map(before.map(l=>[l.id,l]));
      if(!selected.length || selected.length!==actual.layer_ids.length)throw Error('Smart object target missing');
      for(const item of selected){
        for(let at=item;at;at=byId.get(at.parent)){
          if(at.layer.isBackgroundLayer || at.layer.allLocked || at.layer.positionLocked)throw Error('请先解锁目标图层及父组');
          if(at!==item && actual.layer_ids.includes(at.id))throw Error('不能同时选择父组和其子图层逐层转换');
        }
      }
      const pending=selected.filter(l=>l.layer.kind!==k.SMARTOBJECT),mapping=new Map(selected.map(l=>[l.id,l.id]));
      if(!pending.length)return {verified:true,unchanged:true,count:selected.length,converted_count:0,command:request.command,selection_context:readFeedback()};
      const bounds=l=>{const b=l.boundsNoEffects;return ['left','top','right','bottom'].map(key=>b[key]);};
      const positions=new Map(pending.map(l=>[l.id,bounds(l.layer)]));
      if([...positions.values()].some(b=>b.some(v=>!Number.isFinite(v))))throw Error('逐层转换位置尚未确认');
      const removedById=new Map(pending.map(item=>{
        const ids=new Set([item.id]);for(const l of before)if(ids.has(l.parent))ids.add(l.id);return [item.id,ids];
      }));
      const pairs=rows=>rows.map(l=>[l.id,l.parent]);
      const original=pairs(before);let expectedTree=original;
      const history=await context.hostControl.suspendHistory({documentID:doc.id,name:'Menu convert each smart object'});
      async function batch(descriptors){const values=await ps.action.batchPlay(descriptors,{});if(values.some(v=>v._obj==='error'))throw Error('Photoshop 拒绝逐层转换智能对象');}
      const selectId=id=>({_obj:'select',_target:[{_ref:'layer',_id:id},{_ref:'document',_id:doc.id}],makeVisible:false,_options:{dialogOptions:'dontDisplay'}});
      try {
        for(const item of pending){
          check();await batch([selectId(item.id)]);
          const current=await capture();
          if(current.document_id!==doc.id || current.active_layer_id!==item.id || current.layer_ids.join(',')!==String(item.id))throw Error('逐层转换选择核验失败');
          await batch([{_obj:'newPlacedLayer',_options:{dialogOptions:'dontDisplay'}}]);
          const after=await capture(),now=tree(doc.layers),made=now.find(l=>l.id===after.active_layer_id);
          if(after.document_id!==doc.id || after.layer_ids.length!==1 || !made || made.layer.kind!==k.SMARTOBJECT || made.parent!==item.parent || before.some(l=>l.id===made.id))
            throw Error('逐层转换类型／父组／身份核验失败');
          const removed=removedById.get(item.id),position=bounds(made.layer),previous=positions.get(item.id);
          // Native Smart Objects rasterize fractional edges to pixel bounds.
          if(position.some((v,i)=>!Number.isFinite(v) || Math.abs(v-previous[i])>1))throw Error('逐层转换改变了画面位置');
          expectedTree=expectedTree.filter(([id])=>id===item.id || !removed.has(id)).map(([id,parent])=>[id===item.id?made.id:id,parent]);
          if(JSON.stringify(pairs(now))!==JSON.stringify(expectedTree))throw Error('逐层转换改变了原父组或层序');
          mapping.set(item.id,made.id);
        }
        check();const ids=actual.layer_ids.filter(id=>id!==actual.active_layer_id).concat(actual.active_layer_id).map(id=>mapping.get(id));
        await batch(ids.map((id,i)=>({...selectId(id),...(i?{selectionModifier:{_enum:'selectionModifierType',_value:'addToSelection'}}:{})})));
        const after=await capture(),wanted=ids.slice().sort((a,b)=>a-b);
        if(after.document_id!==doc.id || after.active_layer_id!==mapping.get(actual.active_layer_id) || after.layer_ids.join(',')!==wanted.join(',') || JSON.stringify(pairs(tree(doc.layers)))!==JSON.stringify(expectedTree))
          throw Error('逐层转换最终选择／层序核验失败');
        const selection=readFeedback();await context.hostControl.resumeHistory(history,true);
        return {verified:true,count:selected.length,converted_count:pending.length,unchanged_count:selected.length-pending.length,command:request.command,smart_object_ids:ids,selection_context:selection};
      }catch(error){
        try{
          await context.hostControl.resumeHistory(history,false);
          if(!sameTarget(await capture()) || JSON.stringify(pairs(tree(doc.layers)))!==JSON.stringify(original))throw Error('Rollback readback mismatch');
        }catch(_){error.resultUnknown=true;}
        throw error;
      }
    },{commandName:'Menu convert each smart object',timeOut:0});
  }
  async function convert(request) {
    return ps.core.executeAsModal(async context=>{
      if(context.isCancelled || Date.now()>request.expires_at_ms)throw Error('Cancelled or expired');
      const expected=request.target,actual=await capture();
      if(expected?.session!==session || actual.document_id!==expected.document_id || actual.active_layer_id!==expected.active_layer_id || actual.layer_ids.join(',')!==expected.layer_ids?.join(','))
        throw Error('Smart object target changed');
      const doc=ps.app.activeDocument,k=ps.constants.LayerKind;
      function tree(layers,parent=null) {return Array.from(layers).flatMap(l=>[{layer:l,id:l.id,parent},...(l.kind===k.GROUP?tree(l.layers,l.id):[])]);}
      const before=tree(doc.layers),selected=before.filter(l=>actual.layer_ids.includes(l.id));
      if(selected.length!==actual.layer_ids.length)throw Error('Smart object target missing');
      const parent=selected[0].parent;
      if(selected.some(l=>l.parent!==parent))throw Error('请在同一父组内选择要转换的图层');
      let hadMaskOnSmart=false;
      if(selected.length===1 && selected[0].layer.kind===k.SMARTOBJECT){
        const info=await ps.action.batchPlay([
          {_obj:'get',_target:[{_ref:'property',_property:'hasUserMask'},{_ref:'layer',_id:selected[0].id},{_ref:'document',_id:doc.id}],_options:{dialogOptions:'silent'}},
          {_obj:'get',_target:[{_ref:'property',_property:'hasVectorMask'},{_ref:'layer',_id:selected[0].id},{_ref:'document',_id:doc.id}],_options:{dialogOptions:'silent'}},
        ],{});
        hadMaskOnSmart=info[0]?.hasUserMask===true || info[1]?.hasVectorMask===true;
        if(!hadMaskOnSmart)
          return {verified:true,unchanged:true,count:1,command:'convertSmartObject',selection_context:readFeedback()};
      }
      const removed=new Set();
      function packed(l){removed.add(l.id);if(l.kind===k.GROUP)for(const child of l.layers)packed(child);}
      for(const item of selected)packed(item.layer);
      const unchanged=before.filter(l=>!removed.has(l.id)).map(l=>[l.id,l.parent]);
      if(context.isCancelled || Date.now()>request.expires_at_ms)throw Error('Cancelled or expired');
      const history=await context.hostControl.suspendHistory({documentID:doc.id,name:'Menu convert smart object'});
      try {
        const results=await ps.action.batchPlay([{_obj:'newPlacedLayer',_options:{dialogOptions:'dontDisplay'}}],{});
        if(results.some(v=>v._obj==='error'))throw Error('Photoshop 拒绝转换智能对象');
        const after=await capture(),now=tree(doc.layers),made=now.find(l=>l.id===after.active_layer_id);
        if(after.document_id!==actual.document_id || after.layer_ids.length!==1 || !made || made.layer.kind!==k.SMARTOBJECT || made.parent!==parent ||
           (hadMaskOnSmart && made.id===selected[0].id) ||
           JSON.stringify(now.filter(l=>l.id!==made.id).map(l=>[l.id,l.parent]))!==JSON.stringify(unchanged))
          throw Error('智能对象类型／选择／原图层顺序读回不符，已回滚');
        const selection=readFeedback();
        await context.hostControl.resumeHistory(history,true);
        return {verified:true,count:selected.length,command:'convertSmartObject',smart_object_id:made.id,selection_context:selection};
      } catch(error) {
        try {await context.hostControl.resumeHistory(history,false);}catch(_){error.resultUnknown=true;}
        throw error;
      }
    },{commandName:'Menu convert smart object',timeOut:0});
  }
  async function select(request) {
    const timings={},started=Date.now();
    return ps.core.executeAsModal(async context=>{
      timings.modal_wait_ms=Date.now()-started;
      const check=()=>{if(context.isCancelled || Date.now()>request.expires_at_ms)throw Error('Cancelled or expired');};
      check();let at=Date.now();
      const actual=await captureSelection(),expected=request.target;
      if(actual.document_id!==expected.document_id || actual.active_layer_id!==expected.active_layer_id || actual.layer_ids.join(',')!==expected.layer_ids?.join(','))throw Error('Caps target changed');
      timings.target_ms=Date.now()-at;
      const doc=ps.app.activeDocument;
      const order=()=>readOrder(doc,8);
      at=Date.now();const before=await order(),members=new Set(before);
      if(!actual.layer_ids.length || !actual.layer_ids.includes(actual.active_layer_id) || actual.layer_ids.some(id=>!members.has(id)))throw Error('Caps target missing');
      timings.before_tree_ms=Date.now()-at;check();
      const command=request.command,extend=command.startsWith('extend');
      const step={_obj:'select',_target:[{_ref:'layer',_enum:'ordinal',_value:command.endsWith('Above')?'forwardEnum':'backwardEnum'}],makeVisible:false,_options:{dialogOptions:'dontDisplay'}};
      if(extend)step.selectionModifier={_enum:'selectionModifierType',_value:'addToSelection'};
      const descriptors=[];
      if(!extend && actual.layer_ids.length>1)descriptors.push({_obj:'select',_target:[{_ref:'layer',_id:actual.active_layer_id}],makeVisible:false,_options:{dialogOptions:'dontDisplay'}});
      descriptors.push(step);at=Date.now();
      let rejected;
      try {rejected=(await ps.action.batchPlay(descriptors,{})).find(v=>v._obj==='error');}
      catch(error) {rejected=error;}
      if(rejected) {
        try {
          const sameTarget=value=>value.document_id===actual.document_id && value.active_layer_id===actual.active_layer_id && value.layer_ids.join(',')===actual.layer_ids.join(',');
          const current=await captureSelection(),currentOrder=await order();
          if(current.document_id!==actual.document_id || currentOrder.join(',')!==before.join(','))throw Error('Selection recovery target changed');
          if(!sameTarget(current)) {
            // Only undo our verified multi-selection collapse, never a later target change.
            if(descriptors.length!==2 || current.active_layer_id!==actual.active_layer_id || current.layer_ids.join(',')!==String(actual.active_layer_id))throw Error('Selection recovery identity changed');
            const ids=actual.layer_ids.filter(id=>id!==actual.active_layer_id).concat(actual.active_layer_id);
            const restore=ids.map((id,i)=>({_obj:'select',_target:[{_ref:'layer',_id:id},{_ref:'document',_id:actual.document_id}],makeVisible:false,
              ...(i?{selectionModifier:{_enum:'selectionModifierType',_value:'addToSelection'}}:{}),_options:{dialogOptions:'dontDisplay'}}));
            const results=await ps.action.batchPlay(restore,{});
            if(results.some(v=>v._obj==='error') || !sameTarget(await captureSelection()) || (await order()).join(',')!==before.join(','))throw Error('Selection recovery readback mismatch');
          }
        } catch(error) {
          const unknown=Error('选层失败，原选择恢复结果待核对；不重发');unknown.resultUnknown=true;throw unknown;
        }
        if(rejected.result===-128 || rejected.cancelled===true)return {verified:true,cancelled:true,rollback_verified:true,count:0,command,selection_context:readFeedback(),selection_timings_ms:timings};
        throw Error(rejected.message||'Photoshop rejected selection');
      }
      timings.select_ms=Date.now()-at;at=Date.now();
      const after=await captureSelection(),now=await order();
      if(after.document_id!==actual.document_id || now.length!==before.length || now.some(id=>!members.has(id)))throw Error('Caps document/layer identity changed');
      if(extend?actual.layer_ids.some(id=>!after.layer_ids.includes(id)):after.layer_ids.length!==1)throw Error('Layer selection readback mismatch');
      if(now.join(',')!==before.join(','))throw Error('Caps layer order changed');
      timings.after_tree_ms=Date.now()-at;at=Date.now();
      const feedback=readFeedback();
      // No deferred old snapshot: complete only with current capabilities.
      if(feedback && (feedback.document_id!==after.document_id || feedback.layer_ids.join(',')!==after.layer_ids.join(',')))throw Error('Caps feedback identity changed');
      timings.feedback_ms=Date.now()-at;
      return {verified:true,count:actual.layer_ids.length,command,selection_context:feedback,selection_timings_ms:timings};
    },{commandName:'Menu '+request.command,timeOut:0});
  }
  async function execute(request,source=null) {
    const command=request.command,expected=request.target;
    if(!commands.includes(command) || expected?.session!==session)throw Error('Unsupported Caps command/session');
    if(command==='convertSmartObject')return convert(request);
    if(command==='convertSmartObjectsIndividually')return convertIndividually(request);
    if(['selectAbove','selectBelow','extendAbove','extendBelow'].includes(command))return select(request);
    if(command==='copyStyle' || command==='pasteStyle')return styles(request,source);
    const groupStarted=command==='collapseGroups'?Date.now():0;
    let groupFinished;
    const result=await ps.core.executeAsModal(async context=>{
      if(context.isCancelled || Date.now()>request.expires_at_ms)throw Error('Cancelled or expired');
      if(command==='collapseGroups'){
        const group=await collapseGroups(context,request,groupStarted);
        groupFinished=Date.now();
        return group;
      }
      const actual=await capture();
      if(actual.document_id!==expected.document_id || actual.active_layer_id!==expected.active_layer_id || actual.layer_ids.join(',')!==expected.layer_ids?.join(','))throw Error('Caps target changed');
      const doc=ps.app.activeDocument;
      const toDocumentEdge=command==='moveDocumentTop' || command==='moveDocumentBottom';
      const before=await readOrder(doc,32,toDocumentEdge);
      const order=toDocumentEdge?before.map(([id])=>id):before,membership=new Set(order);
      const selected=Array.from(doc.activeLayers),active=selected.find(l=>l.id===actual.active_layer_id);
      if(context.isCancelled || Date.now()>request.expires_at_ms)throw Error('Cancelled or expired');
      if(!active || selected.length!==actual.layer_ids.length || selected.some(l=>!actual.layer_ids.includes(l.id) || !membership.has(l.id)))throw Error('Caps target missing');
      if((command==='editStyle' || command==='renameLayer') && selected.length!==1)throw Error('此操作需要单选图层');
      if(command==='renameLayer') {
        if(active.isBackgroundLayer)throw Error('背景图层无法直接重命名');
        if(!await ps.core.performMenuCommand({commandID:2983}))throw Error('当前图层无法重命名');
        return {verified:true,count:1,command,selection_context:readFeedback()};
      }
      if(selected.some(l=>l.isBackgroundLayer || l.allLocked || l.positionLocked))throw Error('请先解锁目标图层');
      async function batch(descriptors){const values=await ps.action.batchPlay(descriptors,{});if(values.some(v=>v._obj==='error')){const v=values.find(v=>v._obj==='error');const e=Error(v.message || 'Photoshop rejected command');e.cancelled=v.result===-128;throw e;}return values;}
      async function effects(){return (await readLayerEffects(ps,doc,[active.id]))[0].layerEffects;}
      let history=null;
      if(command!=='editStyle')history=await context.hostControl.suspendHistory({documentID:doc.id,name:'Menu '+command});
      try {
        let verifyOrder=null;
        if(command==='moveUp' || command==='moveDown') {
          const parent=active.parent,parentId=parent?.id??null;
          if(selected.some(l=>(l.parent?.id??null)!==parentId))throw Error('请在同一父组内移动');
          const siblings=Array.from(parent?parent.layers:doc.layers),indices=siblings.map((l,i)=>actual.layer_ids.includes(l.id)?i:-1).filter(i=>i>=0);
          if(indices.length!==selected.length || indices.at(-1)-indices[0]+1!==indices.length)throw Error('请先选择相邻图层');
          const up=command==='moveUp',anchor=siblings[up?indices[0]-1:indices.at(-1)+1];
          if(anchor && !anchor.isBackgroundLayer){const chosen=siblings.filter(l=>actual.layer_ids.includes(l.id));for(const layer of up?chosen:chosen.reverse())await layer.move(anchor,up?ps.constants.ElementPlacement.PLACEBEFORE:ps.constants.ElementPlacement.PLACEAFTER);}
          const next=Array.from(parent?parent.layers:doc.layers,l=>l.id),expectedOrder=siblings.map(l=>l.id);
          if(anchor && !anchor.isBackgroundLayer){const chosen=expectedOrder.filter(id=>actual.layer_ids.includes(id)),others=expectedOrder.filter(id=>!actual.layer_ids.includes(id));let at=others.indexOf(anchor.id)+(up?0:1);others.splice(at,0,...chosen);if(next.join(',')!==others.join(','))throw Error('Step order readback mismatch');}
        } else if(toDocumentEdge) {
          const parentId=l=>l.parent?.id===doc.id?null:l.parent?.id??null;
          const parent=parentId(active);
          if(selected.some(l=>parentId(l)!==parent))throw Error('请在同一父组内选择图层');
          for(let p=active.parent;p && p.id!==doc.id;p=p.parent)if(p.allLocked || p.positionLocked)throw Error('请先解锁父组');
          const ids=new Set(actual.layer_ids),moving=new Set(ids);
          for(const [id,parent] of before)if(moving.has(parent))moving.add(id);
          const siblings=Array.from(active.parent?.layers??doc.layers),chosen=siblings.filter(l=>ids.has(l.id));
          if(chosen.length!==selected.length)throw Error('文档排序目标不完整');
          const top=command==='moveDocumentTop',roots=Array.from(doc.layers),others=roots.filter(l=>!ids.has(l.id));
          const anchor=top?others[0]:others.at(-1),background=anchor?.isBackgroundLayer;
          if(anchor)for(const l of top || background?chosen:[...chosen].reverse()) {
            if(context.isCancelled)throw Error('Cancelled');
            await l.move(anchor,top || background?ps.constants.ElementPlacement.PLACEBEFORE:ps.constants.ElementPlacement.PLACEAFTER);
          }
          verifyOrder=now=>{
            const expected=chosen.map(l=>l.id),rootIds=Array.from(doc.layers).filter(l=>!l.isBackgroundLayer).map(l=>l.id);
            const edge=top?rootIds.slice(0,chosen.length):rootIds.slice(-chosen.length);
            if(edge.join(',')!==expected.join(',') || chosen.some(l=>parentId(l)!==null) ||
               !sameDescriptor(now.filter(([id])=>!moving.has(id)),before.filter(([id])=>!moving.has(id))) ||
               !sameDescriptor(now.filter(([id])=>moving.has(id)),before.filter(([id])=>moving.has(id)).map(([id,parent])=>[id,ids.has(id)?null:parent])))
              throw Error('文档排序父组／层序读回不符，已回滚');
          };
        } else {
          // Photoshop edits the current effects object in its own dialog.
          // Never replace existing effects with an empty object before showing.
          const value=await effects() || {_obj:'layerEffects',scale:{_unit:'percentUnit',_value:100}};
          await batch([{_obj:'set',_target:[{_ref:'property',_property:'layerEffects'},{_ref:'layer',_id:active.id}],to:value,_options:{dialogOptions:'display'}}]);
        }
        const after=await capture(),afterOrder=await readOrder(doc,32,toDocumentEdge);
        const now=toDocumentEdge?afterOrder.map(([id])=>id):afterOrder;
        if(after.document_id!==actual.document_id || now.length!==order.length || now.some(id=>!membership.has(id)))throw Error('Caps document/layer identity changed');
        if(after.layer_ids.join(',')!==actual.layer_ids.join(','))throw Error('Caps selection changed');
        if(!['moveUp','moveDown','moveDocumentTop','moveDocumentBottom'].includes(command) && now.join(',')!==order.join(','))throw Error('Caps layer order changed');
        if(verifyOrder)verifyOrder(afterOrder);
        if(history)await context.hostControl.resumeHistory(history,true);
        return {verified:true,count:selected.length,command,selection_context:readFeedback()};
      } catch(error) {
        if(history){try{await context.hostControl.resumeHistory(history,false);}catch(_){error.resultUnknown=true;}}
        if(error.cancelled)return {verified:true,cancelled:true,count:0,command,selection_context:readFeedback()};
        throw error;
      }
    },{commandName:'Menu '+command,interactive:command==='editStyle' || command==='renameLayer',timeOut:0});
    if(groupFinished && result?.group_timings_ms)result.group_timings_ms.modal_exit_ms=Date.now()-groupFinished;
    return result;
  }
  return {commands,execute,groupEvent,observeGroups,styleClipboard:()=>styleClipboard,clearStyle:()=>{styleClipboard=false;}};
}

function createLayerCommand(ps,session,{extendedColors,nativeSelection,capture,selectionContext,
  creationTree,inheritedLabels,quickCommands,shapeTools,selectShapeTool}) {
  const colors = new Set(['none','red','orange','yellowColor','grain','blue','violet','gray','seafoam','indigo','magenta','fuchsia']);
  return async function executeLayerCommand(request) {
    const command = request.command || 'label';
    const quickIndex=quickCommands.indexOf(command);
    const tool=shapeTools.get(command);
    if (!tool && !['label','select','moveToTop','moveToBottom'].includes(command) && quickIndex<0) throw Error('Unknown command');
    if (command === 'label' && !colors.has(request.color)) throw Error('Unknown label color');
    if(command==='label' && ['seafoam','indigo','magenta','fuchsia'].includes(request.color) && !extendedColors)throw Error('当前 Photoshop 缺少图层标签操作接口');
    const expected = request.target;
    if (!expected || expected.session !== session) throw Error('Plugin session changed');
    if(tool)return selectShapeTool(request,expected,tool);
    // activeLayer can point at a previous layer even when activeLayers is empty.
    const atRoot=quickIndex>=0 && command!=='layer.group' &&
      Array.isArray(expected.layer_ids) && !expected.layer_ids.length;
    async function creationTarget(){
      if(!atRoot)return capture();
      const doc=ps.app.activeDocument;
      if(!Number.isInteger(expected.document_id) || expected.document_id<=0 || expected.active_layer_id!==null ||
          !doc || doc.id!==expected.document_id || doc.activeLayers.length!==0 || ps.app.activeDocument.id!==doc.id)
        throw Error('Document or layer target changed');
      return {session,document_id:doc.id,active_layer_id:null,layer_ids:[]};
    }
    const started=Date.now(),timings={};
    return ps.core.executeAsModal(async context => {
      timings.modal_wait_ms=Date.now()-started;
      if (context.isCancelled || Date.now() > request.expires_at_ms) throw Error('Cancelled or expired');
      let stageStarted=Date.now();
      const actual = await creationTarget();
      if (actual.document_id !== expected.document_id || actual.active_layer_id !== expected.active_layer_id ||
          !Array.isArray(expected.layer_ids) || actual.layer_ids.join(',') !== expected.layer_ids.join(','))
        throw Error('Document or layer target changed');
      if (context.isCancelled || Date.now() > request.expires_at_ms) throw Error('Cancelled or expired');
      timings.target_ms=Date.now()-stageStarted;stageStarted=Date.now();
      // A locked Background has no color property in PS 24. Setting it as a
      // layer converts it and allocates a new ID. Reject the whole selection
      // before history/write rather than silently unlocking or partially coloring.
      if (command === 'label' && ps.app.activeDocument.activeLayers.some(layer => layer.isBackgroundLayer))
        throw Error('背景图层不支持颜色标签，请先解锁背景图层；本次未修改任何图层');
      // Creation needs its own mask, not neighbouring-layer/sort capabilities.
      // All document/selection/type/lock/mode/depth checks remain fresh.
      const eligibility=selectionContext(quickIndex>=0),bit={select:1,label:2,moveToTop:4,moveToBottom:8}[command];
      if(quickIndex>=0 ? !(eligibility.quick_mask & (1<<quickIndex)) : !(eligibility.mask & bit))throw Error(quickIndex>=0?
        '当前文档模式／位深或选择不支持此操作；打组需同一父组、非背景且未锁定':command==='label'?'当前图层类型未识别，未修改图层':
        command==='select'?'当前选择没有可选的组内／相邻图层':
        '当前选择不可排序：背景、位置锁定、跨组选择或已经位于目标位置');
      timings.eligibility_ms=Date.now()-stageStarted;stageStarted=Date.now();
      const history = await context.hostControl.suspendHistory({documentID:actual.document_id,name:quickIndex>=0?'Menu '+command:'Menu layer label'});
      timings.history_open_ms=Date.now()-stageStarted;stageStarted=Date.now();
      try {
        if(quickIndex>=0) {
          const doc=ps.app.activeDocument,k=ps.constants.LayerKind;
          const kinds=[k.NORMAL,k.SOLIDFILL,k.GROUP,k.CURVES,k.HUESATURATION,k.COLORBALANCE,k.BLACKANDWHITE];
          // Reuse original type reads inside this modal; reread the actual
          // tree/order and every new node, without another full anchor walk.
          const knownGroups=new Map(),knownLayers=new Map(),largeTree={};let visited=0;
          function allIds(layers,bounded=false,ids=[]) {
            // Materialising the entire collection first defeats a bounded prefix.
            for(let i=0,n=layers.length;i<n;i++){
              if(bounded && visited>=32)throw largeTree;
              visited++;
              const l=layers[i],id=l.id,group=knownGroups.has(id)?knownGroups.get(id):l.kind===k.GROUP;
              knownGroups.set(id,group);knownLayers.set(id,l);
              ids.push(id);
              if(group)allIds(l.layers,bounded,ids);
            }
            return ids;
          }
          // Native grouping intentionally reparents existing members. It keeps
          // its separate DOM verification, as do small trees and old hosts.
          const kindThreshold=command==='layer.group'?Infinity:128;
          let before,treeReader='dom',originalRows=null;
          try {before=allIds(doc.layers,true);}catch(error) {
            if(error!==largeTree)throw error;
            try {
              const native=await creationTree(doc,{kindThreshold});
              // The partial DOM prefix is independently known in this modal.
              // Never accept an alternate tree that contradicts those reads.
              if([...knownGroups].some(([id,group])=>native.groups.get(id)!==group)||
                  [...knownLayers.keys()].join(',')!==native.order.slice(0,knownLayers.size).join(','))throw Error('Native tree prefix differs');
              before=native.order;knownGroups.clear();for(const [id,group] of native.groups)knownGroups.set(id,group);
              if(before.length>=kindThreshold)originalRows=native.rows;
              treeReader='batch';
            }catch(_) {before=allIds(doc.layers);treeReader='dom-fallback';}
          }
          // A read failure may fall back; a changed/cancelled write target may
          // not. No mutation has happened yet, and no request is replayed.
          const fresh=await creationTarget();
          if(context.isCancelled||Date.now()>request.expires_at_ms||fresh.document_id!==actual.document_id||
              fresh.active_layer_id!==actual.active_layer_id||fresh.layer_ids.join(',')!==actual.layer_ids.join(','))throw Error('Creation target changed or expired');
          const anchor=atRoot?null:treeReader==='dom'?knownLayers.get(actual.active_layer_id):Array.from(doc.activeLayers).find(l=>l.id===actual.active_layer_id);
          if(!atRoot && !anchor)throw Error('新建图层目标已改变');
          // A selected group receives its new layer inside, like native PS.
          if(!atRoot && (!before.includes(anchor.id)||knownGroups.get(anchor.id)!==(anchor.kind===k.GROUP)))throw Error('Creation anchor membership changed');
          const insideGroup=!atRoot && command!=='layer.group' && knownGroups.get(anchor.id);
          if(insideGroup){
            // PS inserts above a collapsed group. Expand only the selected
            // group, inside this history transaction, before native make.
            const property='layerSectionExpanded';
            const target=[{_ref:'property',_property:property},{_ref:'layer',_id:anchor.id}];
            const checkAnchor=async()=>{
              const current=await creationTarget();
              if(context.isCancelled || Date.now()>request.expires_at_ms ||
                  current.document_id!==actual.document_id || current.active_layer_id!==anchor.id ||
                  current.layer_ids.join(',')!==actual.layer_ids.join(',') || anchor.kind!==k.GROUP)
                throw Error('Creation target changed or expired');
            };
            const expanded=async()=>{
              const [row]=await ps.action.batchPlay([{_obj:'get',_target:target,_options:{dialogOptions:'silent'}}],{});
              await checkAnchor();
              return row?.[property];
            };
            if(await expanded()===false){
              const [result]=await ps.action.batchPlay([{_obj:'set',_target:target,to:true,
                _options:{dialogOptions:'dontDisplay'}}],{immediateRedraw:false});
              await checkAnchor();
              if(!result || result._obj==='error' || await expanded()!==true)
                throw Error('无法展开选中的图层组，已取消新建');
            }
          }
          const parentLayer=insideGroup?anchor:anchor?.parent;
          const parentId=parentLayer?parentLayer.id:null;
          const siblingLayers=()=>parentLayer?parentLayer.layers:doc.layers;
          const parentKey=row=>row.parentLayerID>0?row.parentLayerID:null;
          const siblings=originalRows?originalRows.filter(row=>parentKey(row)===parentId).map(row=>row.layerID):
            Array.from(siblingLayers(),l=>l.id);
          if(originalRows && !insideGroup && !atRoot && !siblings.includes(anchor.id))throw Error('新建图层父组已改变');
          timings.tree_before_ms=Date.now()-stageStarted;stageStarted=Date.now();
          let placementMoves=0,placeholderUsed=false;
          function position(layer) {
            const parent=layer.parent,order=Array.from(siblingLayers(),l=>l.id);
            const index=order.indexOf(layer.id),anchorIndex=order.indexOf(anchor?.id);
            const positioned=(parent?parent.id:null)===parentId && index>=0 &&
              (atRoot || insideGroup?index===0:anchorIndex>=0 && index+1===anchorIndex);
            if(!positioned || order.filter(id=>id!==layer.id).join(',')!==siblings.join(','))
              throw Error('新建图层位置核验失败：PS 原生创建位置不符，已回滚；未移动图层');
          }
          if(atRoot){
            const current=selectionContext(true);
            if(current.document_id!==actual.document_id || current.kind!=='none' || current.selection_count!==0 ||
                !(current.quick_mask & (1<<quickIndex)) || context.isCancelled || Date.now()>request.expires_at_ms)
              throw Error('Creation target changed or expired');
          }
          let created;
          if(command==='layer.new') {
            // Leave name unspecified: Photoshop owns its localized Layer N
            // naming/counter, exactly as its native New Layer command does.
            const results=await ps.action.batchPlay([{_obj:'make',_target:[{_ref:'layer'}],_options:{dialogOptions:'dontDisplay'}}],{});
            if(results.some(r=>r._obj==='error'))throw Error('Photoshop 拒绝新建空白图层');
            created=doc.activeLayers[0];
            if(!created || before.includes(created.id))throw Error('新建空白图层读取失败');
          }
          else if(command==='layer.group')created=await doc.createLayerGroup({fromLayers:Array.from(doc.activeLayers)});
          else {
            // Photoshop may consume the active empty pixel layer when making
            // a fill/adjustment. Give it a disposable layer inside this same
            // history transaction so the user's selected layer is preserved.
            // Only an empty/uncertain pixel layer needs a disposable anchor.
            // Bounds without effects prove pixels exist; non-pixel/background
            // layers are not consumed by Photoshop's native make command.
            let mayConsume=anchor?.kind===k.NORMAL && !anchor.isBackgroundLayer;
            if(mayConsume) {
              try {
                const b=anchor.boundsNoEffects;
                if(b && ['left','top','right','bottom'].every(key=>Number.isFinite(b[key])) && b.right>b.left && b.bottom>b.top)
                  mayConsume=false;
              } catch(_) {} // Unknown bounds keep the original protection.
            }
            let placeholder=null;
            if(mayConsume) {
              // Native make inserts above the selected layer. DOM createLayer
              // starts at the document top and its later move is visibly jarring.
              const made=await ps.action.batchPlay([{_obj:'make',_target:[{_ref:'layer'}],_options:{dialogOptions:'dontDisplay'}}],{immediateRedraw:false});
              if(made.some(r=>r._obj==='error'))throw Error('PS 拒绝创建保护层');
              placeholder=doc.activeLayers[0];placeholderUsed=true;
              if(!placeholder || before.includes(placeholder.id))throw Error('保护层创建读取失败');
              position(placeholder);
            }
            let type;
            if(command==='layer.solid') {
              // An empty solidColorLayer descriptor tells Photoshop to use
              // its current foreground in the make itself. Reading it via
              // UXP first can fail or lose precision during RGB conversion.
              if(context.isCancelled || Date.now()>request.expires_at_ms)throw Error('Cancelled or expired');
              type={_obj:'solidColorLayer'};
            } else {
              const defaults={
                'adjustment.curves':{_obj:'curves',presetKind:{_enum:'presetKindType',_value:'presetKindDefault'}},
                'adjustment.hueSaturation':{_obj:'hueSaturation',presetKind:{_enum:'presetKindType',_value:'presetKindDefault'},colorize:false},
                'adjustment.colorBalance':{_obj:'colorBalance',shadowLevels:[0,0,0],midtoneLevels:[0,0,0],highlightLevels:[0,0,0],preserveLuminosity:true},
                'adjustment.blackWhite':{_obj:'blackAndWhite',red:40,yellow:60,grain:40,cyan:60,blue:20,magenta:80,useTint:false}
              };
              type=defaults[command];
            }
            const obj=command==='layer.solid'?'contentLayer':'adjustmentLayer';
            const results=await ps.action.batchPlay([{_obj:'make',_target:[{_ref:obj}],using:{_obj:obj,type},_options:{dialogOptions:'dontDisplay'}}],{});
            if(results.some(r=>r._obj==='error'))throw Error('Photoshop 拒绝创建图层');
            created=doc.activeLayers[0];
            if(created && placeholder && placeholder.id!==created.id && allIds(doc.layers).includes(placeholder.id))await placeholder.delete();
          }
          timings.creation_ms=Date.now()-stageStarted;stageStarted=Date.now();
          if(created && command!=='layer.group')position(created);
          let verifiedTree=null;
          if(originalRows && created){
            // A read can fall back. A complete but contradictory snapshot must
            // roll back, never retry the make or ignore the disagreement.
            try {verifiedTree=await creationTree(doc,{kindThreshold});}catch(_) {}
            if(verifiedTree){
              const retained=verifiedTree.rows.filter(row=>row.layerID!==created.id);
              const addedRow=verifiedTree.rows.find(row=>row.layerID===created.id);
              if(!addedRow || parentKey(addedRow)!==parentId || retained.length!==originalRows.length ||
                  retained.some((row,i)=>{
                    const old=originalRows[i];
                    return row.layerID!==old.layerID || parentKey(row)!==parentKey(old) ||
                      row.layerKind!==old.layerKind || row.layerSection._value!==old.layerSection._value;
                  }))throw Error('原图层顺序、类型或父组核验失败');
            }
          }
          const afterIds=verifiedTree?verifiedTree.order:allIds(doc.layers),after=new Set(afterIds),original=new Set(before);
          const added=[...after].filter(id=>!original.has(id));
          const createdId=created && created.id,createdKind=created && created.kind;
          if(!created || createdKind!==kinds[quickIndex] || added.length!==1 || added[0]!==createdId ||
              before.some(id=>!after.has(id)))throw Error('新图层类型／数量核验失败：'+JSON.stringify({actual:created && created.kind,expected:kinds[quickIndex],id:created && created.id,added,before,after:[...after]}));
          if(command!=='layer.group' && afterIds.filter(id=>id!==created.id).join(',')!==before.join(','))throw Error('原图层顺序核验失败');
          if(command==='layer.group' && Array.from(created.layers,l=>l.id).sort((a,b)=>a-b).join(',')!==actual.layer_ids.join(','))
            throw Error('打组成员核验失败');
          if(context.isCancelled)throw Error('Cancelled or expired');
          if((atRoot || originalRows) && (ps.app.activeDocument.id!==actual.document_id || doc.activeLayers.length!==1 ||
              doc.activeLayers[0].id!==createdId))throw Error('新建图层选中状态核验失败');
          const name=created.name,parent=created.parent;
          const result={verified:true,command,layer_id:createdId,name,kind:createdKind,
            parent_id:parent?parent.id:null,anchor_id:anchor?.id??null,count:command==='layer.group'?actual.layer_ids.length:1,
            placement_moves:placementMoves,placeholder_used:placeholderUsed,tree_reader:treeReader,tree_count:before.length,
            verify_reader:verifiedTree?'batch':originalRows?'dom-fallback':'dom'};
          timings.verify_ms=Date.now()-stageStarted;stageStarted=Date.now();
          // Read the new state while the same PS modal still owns the target.
          // Metadata failure cannot undo a successfully verified creation:
          // the caller falls back to its normal full post-operation snapshot.
          // The native strategy must read fresh capabilities after modal exit;
          // it cannot reuse this prepared DOM context. Avoid building a full
          // snapshot that main.js always discards. Keep the DOM strategy's
          // existing prepared-context identity check and all write validation.
          if(!nativeSelection)try {result.selection_context=selectionContext();}catch(_) {}
          result.selection_feedback=nativeSelection?'fresh-native-after-modal':'prepared-dom';
          timings.selection_prepare_ms=Date.now()-stageStarted;stageStarted=Date.now();
          await context.hostControl.resumeHistory(history,true);
          timings.history_commit_ms=Date.now()-stageStarted;
          return {...result,timings_ms:timings};
        }
        if (command !== 'label') {
          const doc = ps.app.activeDocument;
          function find(layers,id) { for(const layer of layers) { if(layer.id===id)return layer; if(layer.kind===ps.constants.LayerKind.GROUP) {const hit=find(layer.layers,id);if(hit)return hit;} } }
          const active=find(doc.layers,actual.active_layer_id);
          const siblings=Array.from(active.parent ? active.parent.layers : doc.layers);
          let affected=[];
          if(command==='select') {
            let selected;
            if(active.kind===ps.constants.LayerKind.GROUP) selected=Array.from(active.layers);
            else { const index=siblings.findIndex(x=>x.id===active.id);let start=index,end=index;
              while(start>0 && siblings[start-1].kind!==ps.constants.LayerKind.GROUP)start--;
              while(end+1<siblings.length && siblings[end+1].kind!==ps.constants.LayerKind.GROUP)end++;
              selected=siblings.slice(start,end+1);
            }
            if(!selected.length)throw Error('No layers in group');
            for(let i=0;i<selected.length;i++) {
              const d={_obj:'select',_target:[{_ref:'layer',_id:selected[i].id}],makeVisible:false};
              if(i)d.selectionModifier={_enum:'selectionModifierType',_value:'addToSelection'};
              const result=await ps.action.batchPlay([d],{});if(result.some(x=>x._obj==='error'))throw Error('Selection failed');
            }
            affected=selected.map(x=>x.id).sort((a,b)=>a-b);
            if((await capture()).layer_ids.join(',')!==affected.join(','))throw Error('Selection readback mismatch');
          } else {
            const selected=siblings.filter(x=>actual.layer_ids.includes(x.id));
            if(selected.length!==actual.layer_ids.length || selected.some(x=>x.isBackgroundLayer))throw Error('Select movable layers within one parent');
            const others=siblings.filter(x=>!actual.layer_ids.includes(x.id));
            if(others.length) {
              const top=command==='moveToTop',anchor=top?others[0]:others[others.length-1];
              const order=top?selected:[...selected].reverse();
              const placement=top||anchor.isBackgroundLayer?ps.constants.ElementPlacement.PLACEBEFORE:ps.constants.ElementPlacement.PLACEAFTER;
              // Bottom above a locked background must preserve the original order.
              for(const layer of (!top&&anchor.isBackgroundLayer?selected:order))await layer.move(anchor,placement);
            }
            affected=selected.map(x=>x.id);
            const reordered=Array.from(active.parent?active.parent.layers:doc.layers).filter(x=>!x.isBackgroundLayer).map(x=>x.id);
            const edge=command==='moveToTop'?reordered.slice(0,affected.length):reordered.slice(-affected.length);
            if(edge.join(',')!==affected.join(','))throw Error('Order readback mismatch');
          }
          await context.hostControl.resumeHistory(history,true);
          return {verified:true,count:affected.length,command};
        }
        const results = await ps.action.batchPlay([{_obj:'set',_target:[{_ref:'layer',_enum:'ordinal',_value:'targetEnum'}],
          to:{_obj:'layer',color:{_enum:'color',_value:request.color}},_options:{dialogOptions:'dontDisplay'}}], {});
        if (results.some(result => result._obj === 'error')) throw Error('Photoshop rejected label');
        const verified = await ps.action.batchPlay(actual.layer_ids.map(id=>({_obj:'get',
          _target:[{_ref:'property',_property:'color'},{_ref:'layer',_id:id},{_ref:'document',_id:actual.document_id}]})), {});
        if (verified.length !== actual.layer_ids.length || verified.some(v=>!v.color || v.color._value !== request.color))
          throw Error('Label readback mismatch');
        let inherited=0;
        if(request.color==='none' && ps.constants)inherited=await inheritedLabels(actual);
        await context.hostControl.resumeHistory(history, true);
        return {verified:true, count:actual.layer_ids.length, inherited, color:request.color, target:actual};
      } catch (error) {
        try {await context.hostControl.resumeHistory(history, false);}
        catch(_) {error.resultUnknown=true;}
        throw error;
      }
    }, {commandName:'Menu layer label', timeOut:0});
  }
}

module.exports={createMoveGuard,createLayerMove,createCapsActions,createLayerCommand};
