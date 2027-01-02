// Keep source layers intact. Only transform new, individually identified copies.
module.exports = function createArrangement(ps, session, captureSelection, options={}) {
  const ns='https://15100px.menu/ns/arrangement/1.0/';
  const reference=options?.canvasReference||null;
  const ref=id=>({_ref:'layer',_id:id});
  const px=_value=>({_unit:'pixelsUnit',_value});
  const pct=_value=>({_unit:'percentUnit',_value});
  const validID=id=>Number.isSafeInteger(id)&&id>0;
  const same=(a,b)=>JSON.stringify(a)===JSON.stringify(b);
  const ids=list=>Array.from(list,l=>l.id);
  const sameIDs=(a,b)=>same([...a].sort((x,y)=>x-y),[...b].sort((x,y)=>x-y));
  const targetMatches=(a,b)=>a?.session===session && b?.session===session &&
    a.document_id===b.document_id && a.active_layer_id===b.active_layer_id &&
    Array.isArray(a.layer_ids) && Array.isArray(b.layer_ids) && sameIDs(a.layer_ids,b.layer_ids);
  let snapshot=null, seq=0;
  async function play(command) {
    // Scope display options to this descriptor. Never alter PS preferences.
    const dialogOptions=command._obj==='get'?'dontDisplay':'silent';
    const [row]=await ps.action.batchPlay([{...command,_options:{dialogOptions}}],{});
    if(!row || row._obj==='error')throw Error(row?.message||'Photoshop 未返回结果');
    return row;
  }
  const select=id=>play({_obj:'select',_target:[ref(id)],makeVisible:false});
  async function history(){
    const {ID}=await play({_obj:'get',_target:[{_ref:'property',_property:'ID'},
      {_ref:'historyState',_enum:'ordinal',_value:'targetEnum'}]});
    if(!validID(ID))throw Error('无法确认历史记录');
    return ID;
  }
  const xmpProp={_ref:'property',_property:'XMPMetadataAsUTF8'};
  async function readGroup(id, optional=false) {
    const xmp=(await play({_obj:'get',_target:[xmpProp,ref(id)]})).XMPMetadataAsUTF8;
    if(optional && (typeof xmp!=='string' || !xmp.includes(ns)))return null;
    const value=typeof xmp==='string' && xmp.includes(ns) && /arr:source="([^"]+)"/.exec(xmp);
    if(!value || value[1].length>8192)throw Error('请选择源图层或本工具创建的组');
    const meta=JSON.parse(decodeURIComponent(value[1]));
    if(meta?.v!==1 || !Array.isArray(meta.ids) || !meta.ids.every(validID) ||
       meta.ids.length<1 || meta.ids.length>16 || new Set(meta.ids).size!==meta.ids.length ||
       meta.ids.includes(id) || !meta.params || typeof meta.params!=='object')
      throw Error('组参数无效');
    return meta;
  }
  async function saveGroup(id,meta) {
    const value=encodeURIComponent(JSON.stringify(meta));
    if(value.length>8192)throw Error('阵列参数过长');
    const xmp='<x:xmpmeta xmlns:x="adobe:ns:meta/"><rdf:RDF xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#">'+
      '<rdf:Description rdf:about="" xmlns:arr="'+ns+'" arr:source="'+value+'"/></rdf:RDF></x:xmpmeta>';
    await select(id);
    await play({_obj:'set',_target:[xmpProp,{_ref:'layer',_enum:'ordinal',_value:'targetEnum'}],
      to:{_obj:'layer',XMPMetadataAsUTF8:xmp}});
    if(!same(await readGroup(id),meta))throw Error('阵列参数保存后读回不符');
  }
  function geometry(layer) {
    const {left,top,right,bottom}=layer.boundsNoEffects||layer.bounds;
    if(![left,top,right,bottom].every(Number.isFinite)||right<=left||bottom<=top)
      throw Error('不支持空图层或无效的图层边界');
    return {x:(left+right)/2,y:(top+bottom)/2,width:right-left,height:bottom-top};
  }
  async function describe(layer) {
    const isGroup=layer?.kind===ps.constants.LayerKind.GROUP;
    if(!layer || !validID(layer.id) ||
       layer.isBackgroundLayer || layer.locked || layer.allLocked || layer.positionLocked ||
       layer.pixelsLocked || layer.linkedLayers?.length || layer.isClippingMask)
      throw Error('请选择未锁定、未链接且未剪贴的图层或图层组');
    const row=await play({_obj:'get',_target:[ref(layer.id)]});
    if(row.layerID!==layer.id || (!isGroup && row.group) || row.background || Object.keys(row.layerLocking||{})
      .some(k=>k!=='protectNone' && row.layerLocking[k]===true))throw Error('源图层受保护或不可用');
    const fill=!isGroup && row.hasVectorMask && row.adjustment?.[0];
    const c=fill?._obj==='solidColorLayer' && fill.color;
    const rgb=c?._obj==='RGBColor'?[c.red,c.grain??c.green,c.blue]:null;
    return {id:layer.id,...geometry(layer),opacity:layer.opacity,rgb,vector:!isGroup && row.hasVectorMask===true};
  }
  function findSources(doc,wanted) {
    const found=new Map();
    let visited=0;
    function scan(list,locked) {
      for(const layer of Array.from(list)){
        if(++visited>10000)throw Error('文档图层过多');
        if(wanted.includes(layer.id)){
          if(locked)throw Error('源图层所在组已锁定');
          found.set(layer.id,layer);
        }
        if(found.size===wanted.length)return;
        if(layer.kind===ps.constants.LayerKind.GROUP)scan(layer.layers,locked||layer.locked||layer.allLocked);
        if(found.size===wanted.length)return;
      }
    }
    scan(doc.layers,false);
    if(found.size!==wanted.length)throw Error('阵列源图层已删除或不在当前文档');
    const layers=wanted.map(id=>found.get(id));
    if(!layers.every(l=>l.parent?.id===layers[0].parent?.id))throw Error('请选择同一组内的源图层');
    return layers;
  }
  async function readSources(doc,wanted) {
    const rows=[];
    for(const layer of findSources(doc,wanted))rows.push(await describe(layer));
    return rows;
  }
  async function inspect() {
    snapshot=null;
    const target=await captureSelection(), doc=ps.app.activeDocument;
    if(!doc || target.session!==session || doc.id!==target.document_id ||
        !target.layer_ids.length || target.layer_ids.length>16 || !sameIDs(ids(doc.activeLayers),target.layer_ids))
      throw Error('请选择 1 至 16 个源图层');
    const before=await history(), first=doc.activeLayers[0];
    const group=target.layer_ids.length===1 && first.kind===ps.constants.LayerKind.GROUP;
    const meta=group?await readGroup(first.id,true):null;
    const editGroupId=meta?first.id:null;
    const wanted=meta?meta.ids:ids(doc.activeLayers);
    const layers=await readSources(doc,wanted);
    if(before!==await history() || !targetMatches(target,await captureSelection()))throw Error('读取时目标已改变');
    const revision=session+'-arr-'+(++seq);
    const docSize=(Number.isFinite(doc.width) && doc.width>0 && Number.isFinite(doc.height) && doc.height>0)
      ?[doc.width,doc.height,Number.isFinite(doc.resolution) && doc.resolution>0?doc.resolution:72]:null;
    snapshot={before,target,wanted,layers,revision,editGroupId,document:docSize};
    return {revision,target,layers,vector_sources:layers.length>1 && layers.every(l=>l.vector),
      saved:meta?.params||null,
      ...(editGroupId?{edit_group_id:editGroupId}:{}),
      ...(docSize?{document:docSize,canvas_history:before,canvas_reference_available:!!reference}:{})};
  }
  async function canvas(request, writePixels) {
    if(!reference)return {unavailable:true};
    const saved=snapshot, expected=request.arrangement_canvas;
    if(!saved || !saved.document || !expected || expected.revision!==saved.revision ||
       !Number.isSafeInteger(expected.history) || expected.history!==saved.before ||
       !targetMatches(saved.target,request.target))return {stale:true};
    const current=async()=>{
      if(!targetMatches(await captureSelection(),saved.target) || await history()!==expected.history)return false;
      const active=ps.app.activeDocument;
      return active && active.id===saved.target.document_id && active.width===saved.document[0] &&
        active.height===saved.document[1] && (active.resolution||72)===saved.document[2];
    };
    return reference.read({request,saved:{...saved,history:saved.before},expected,current,writePixels});
  }
  function validateItems(items,layers) {
    const inRange=(x,min,max)=>Number.isFinite(x)&&x>=min&&x<=max;
    if(!Array.isArray(items) || !items.length || items.length>128)throw Error('副本数量无效');
    for(const item of items) {
      const source=layers.find(l=>l.id===item?.source);
      if(!source || ![item.x,item.y].every(v=>inRange(v,-300000,300000)) ||
        ![item.width,item.height].every(v=>inRange(v,.01,300000)) ||
        !inRange(item.opacity,0,100) || !inRange(item.angle,-180,180) ||
        item.rgb!==null && (!source.rgb || !Array.isArray(item.rgb) || item.rgb.length!==3 ||
          !item.rgb.every(v=>inRange(v,0,255))))throw Error('无效的阵列副本参数');
    }
  }
  const vectorMask={_ref:'path',_enum:'path',_value:'vectorMask'};
  async function pathComponents(doc,id) {
    const value=await play({_obj:'get',_target:[{_ref:'property',_property:'pathContents'},
      vectorMask,ref(id),{_ref:'document',_id:doc.id}]});
    const paths=value.pathContents?.pathComponents;
    if(!Array.isArray(paths) || !paths.length)throw Error('无法读取形状路径');
    return paths;
  }
  function interpolate(a,b,t,verify=false) {
    const invalid=()=>{throw Error(verify?'矢量路径读回不符':'两个形状的路径结构或节点数量不一致');};
    let count=0;
    function pair(left,right,fn){
      if(!Array.isArray(left) || !left.length || !Array.isArray(right) || left.length!==right.length)invalid();
      return left.map((x,i)=>fn(x,right[i]));
    }
    function coord(x,y) {
      if(!['pixelsUnit','pointsUnit'].includes(x?._unit)||x._unit!==y?._unit||
         !Number.isFinite(x._value)||!Number.isFinite(y._value))invalid();
      if(verify && Math.abs(x._value-y._value)>.05)invalid();
      return {_unit:x._unit,_value:x._value+(y._value-x._value)*t};
    }
    function point(p,q) {
      if(++count>4096)throw Error('矢量变形最多支持 4096 个节点');
      const out={_obj:'pathPoint',smooth:!!p.smooth && !!q.smooth};
      for(const key of ['anchor','forward','backward']){
        const x=p[key]||p.anchor,y=q[key]||q.anchor;
        out[key]={_obj:'paint',horizontal:coord(x?.horizontal,y?.horizontal),vertical:coord(x?.vertical,y?.vertical)};
      }
      return out;
    }
    return pair(a,b,(u,v)=>{
      if(!u.shapeOperation?._value || u.shapeOperation._value!==v.shapeOperation?._value)invalid();
      return {_obj:'pathComponent',shapeOperation:u.shapeOperation,
        subpathListKey:pair(u.subpathListKey,v.subpathListKey,(p,q)=>{
          if(!!p.closedSubpath!==!!q.closedSubpath)invalid();
          return {_obj:'subpathListKey',closedSubpath:!!p.closedSubpath,points:pair(p.points,q.points,point)};
        })};
    });
  }
  async function morphPaths(doc,layers,items) {
    if(layers.length<2 || !layers.every(l=>l.vector))throw Error('请选择带矢量蒙版的形状');
    const paths=new Map();
    for(const layer of layers)paths.set(layer.id,await pathComponents(doc,layer.id));
    for(let i=1;i<layers.length;i++)interpolate(paths.get(layers[i-1].id),paths.get(layers[i].id),.5);
    for(const item of items){
      const i=layers.findIndex(l=>l.id===item.source);
      if(layers[i+1]?.id!==item.end || !paths.has(item.end) ||
        !Number.isFinite(item.fraction) || item.fraction<=0 || item.fraction>=1)throw Error('路径插值段无效');
    }
    return paths;
  }
  async function transform(doc,layer,source,item,paths) {
    await select(layer.id);
    if(paths){
      const interpolated=interpolate(paths.get(item.source),paths.get(item.end),item.fraction);
      // Even a silent Set on a live shape prompts in PS 24. Replace only the
      // duplicate's mask with an ordinary path, without changing a Work Path.
      const saved=await play({_obj:'get',_target:[ref(layer.id)]});
      const density=layer.vectorMaskDensity,feather=layer.vectorMaskFeather;
      const checked=()=>ps.app.activeDocument?.id===doc.id && doc.activeLayers.length===1 &&
        doc.activeLayers[0].id===layer.id && !paths.has(layer.id);
      if(!checked() || saved.layerID!==layer.id || !saved.hasVectorMask ||
         saved.vectorMaskEnabled===false || saved.vectorMaskLinked===false)
        throw Error('副本矢量蒙版未启用、未链接或选择有变化');
      await play({_obj:'delete',_target:[vectorMask]});
      if(!checked())throw Error('重建蒙版时副本已改变');
      await play({_obj:'make',_target:[{_ref:'path'}],at:vectorMask,
        using:{_enum:'vectorMaskEnabled',_value:'revealAll'}});
      if(!checked())throw Error('重建路径时副本已改变');
      await play({_obj:'set',_target:[vectorMask],to:interpolated});
      interpolate(interpolated,await pathComponents(doc,layer.id),0,true);
      if(layer.vectorMaskDensity!==density)layer.vectorMaskDensity=density;
      if(layer.vectorMaskFeather!==feather)layer.vectorMaskFeather=feather;
      const stroke=saved.AGMStrokeStyleInfo;
      let after=await play({_obj:'get',_target:[ref(layer.id)]});
      if(stroke && !same(stroke,after.AGMStrokeStyleInfo) && checked()){
        await play({_obj:'set',_target:[{_ref:'contentLayer',_enum:'ordinal',_value:'targetEnum'}],
          to:{_obj:'shapeStyle',strokeStyle:stroke}});
        after=await play({_obj:'get',_target:[ref(layer.id)]});
      }
      if(!checked() || after.layerID!==layer.id || !after.hasVectorMask ||
         !same(stroke,after.AGMStrokeStyleInfo) || layer.vectorMaskDensity!==density ||
         layer.vectorMaskFeather!==feather)throw Error('重建的描边或矢量蒙版属性读回不符');
    }
    if(item.rgb && !same(source.rgb,item.rgb)) {
      const [red,grain,blue]=item.rgb;
      await play({_obj:'set',_target:[{_ref:'contentLayer',_enum:'ordinal',_value:'targetEnum'}],
        to:{_obj:'shapeStyle',fillContents:{_obj:'solidColorLayer',color:{_obj:'RGBColor',red,grain,blue}}}});
    }
    const before=geometry(layer);
    if(item.angle || before.width!==item.width || before.height!==item.height) {
      await play({_obj:'transform',_target:[ref(layer.id)],
        freeTransformCenterState:{_enum:'quadCenterState',_value:'QCSAverage'},
        width:pct(100*item.width/before.width),height:pct(100*item.height/before.height),
        angle:{_unit:'angleUnit',_value:item.angle},linked:false});
    }
    const at=geometry(layer);
    if(at.x!==item.x || at.y!==item.y)await play({_obj:'move',_target:[ref(layer.id)],
      to:{_obj:'offset',horizontal:px(item.x-at.x),vertical:px(item.y-at.y)}});
    if(layer.opacity!==item.opacity)layer.opacity=item.opacity;
    const back=await describe(layer);
    if(Math.abs(back.x-item.x)>1 || Math.abs(back.y-item.y)>1 || Math.abs(back.opacity-item.opacity)>.4 ||
      !item.angle && (Math.abs(back.width-item.width)>2 || Math.abs(back.height-item.height)>2) ||
      item.rgb && (!back.rgb || item.rgb.some((v,i)=>Math.abs(back.rgb[i]-v)>1)))
      throw Error('副本位置、尺寸、颜色或透明度读回不符');
  }
  async function apply(request) {
    const saved=snapshot, payload=request.arrangement;
    if(!saved || !payload || saved.revision!==payload.revision || !targetMatches(saved.target,request.target))
      throw Error('阵列预览已过期，请重新读取选层');
    snapshot=null;
    const {target,wanted,before,layers,revision}=saved;
    const {items,params}=payload;
    if(!params || !['line','grid','radial','path','blend','repeat'].includes(params.mode))throw Error('阵列模式无效');
    validateItems(items,layers);
    if(params.mode==='repeat' && (layers.length!==2 || params.morph || params.path || params.spacing ||
        params.count!==items.length || items.some(item=>item.source!==layers[1].id)))
      throw Error('续排只能从第二个样本继续复制');
    // Some hosts strip custom fields from errors crossing the modal boundary.
    let unresolved=false;
    try {return await ps.core.executeAsModal(async context=>{
      const doc=ps.app.activeDocument;
      let deadline=request.expires_at_ms;
      let nextProgress=0;
      function progress(done) {
        if(items.length<8 || typeof context.reportProgress!=='function')return;
        const now=Date.now();
        if(done && done<items.length && now<nextProgress)return;
        nextProgress=now+120;
        // The final step still needs grouping, source checks and a verified commit.
        context.reportProgress({value:done/(items.length+1),commandName:
          done===items.length?'核对结果组与源图层':('生成副本 '+done+' / '+items.length)});
      }
      function check(){
        if(!doc || ps.app.activeDocument?.id!==target.document_id || context.isCancelled ||
          !Number.isFinite(deadline) || Date.now()>deadline)throw Error('操作已取消、超时或切换文档');
      }
      async function original(){
        return ps.app.activeDocument?.id===target.document_id && await history()===before &&
          targetMatches(target,await captureSelection()) && same(await readSources(doc,wanted),layers);
      }
      check();
      if(!await original())throw Error('源图层、历史或选层已改变，请重新预览');
      const sources=findSources(doc,wanted);
      const paths=params.morph?await morphPaths(doc,layers,items):null;
      check();
      // Only allow starting within the request lifetime. Bound work separately after entry.
      deadline=Date.now()+90000;
      progress(0);
      check();
      unresolved=true;
      const txn=await context.hostControl.suspendHistory({documentID:doc.id,name:params.mode==='blend'?'混合图层':'阵列复制'});
      const copies=[],created=new Set();
      let committing=false;
      try {
        for(const item of items) {
          check();
          const i=wanted.indexOf(item.source);
          const copy=await sources[i].duplicate();
          if(!validID(copy?.id) || wanted.includes(copy.id) || created.has(copy.id))throw Error('副本身份不符');
          created.add(copy.id);
          copies.push(copy);
          await transform(doc,copy,layers[i],item,paths);
          progress(copies.length);
        }
        check();
        const group=await doc.createLayerGroup({fromLayers:copies});
        if(!validID(group?.id) || wanted.includes(group.id) || !sameIDs(ids(group.layers),[...created]))
          throw Error('生成的组与副本不符');
        group.name=params.mode==='blend'?'混合图层':'阵列复制';
        await saveGroup(group.id,{v:1,ids:wanted,params});
        if(payload.replace_group===true && validID(saved.editGroupId) && saved.editGroupId!==group.id && !wanted.includes(saved.editGroupId)){
          await readGroup(saved.editGroupId);
          await play({_obj:'delete',_target:[ref(saved.editGroupId)]});
          await select(group.id);
        }
        if(!same(await readSources(doc,wanted),layers) || !sameIDs(ids(doc.activeLayers),[group.id]))
          throw Error('源图层或结果组发生变化');
        if(paths)for(const id of wanted)interpolate(paths.get(id),await pathComponents(doc,id),0,true);
        check();
        committing=true;
        await context.hostControl.resumeHistory(txn,true);
        if(await history()===before || !sameIDs(ids(group.layers),[...created]))throw Error('历史记录或结果组未确认');
        return {verified:true,revision,document_id:doc.id,group_id:group.id,count:created.size};
      } catch(error) {
        if(!committing){
          let restored=false;
          try {
            await context.hostControl.resumeHistory(txn,false);
            restored=await original();
          } catch(_){}
          if(restored){unresolved=false;throw error;}
        }
        throw error;
      }
    },{commandName:'混合与阵列'});} catch(error) {
      if(!unresolved)throw error;
      const unknown=Error('阵列写入或恢复结果未确认，不重发。'+String(error));
      unknown.resultUnknown=true;
      throw unknown;
    }
  }
  return {inspect,apply,canvas};
};
